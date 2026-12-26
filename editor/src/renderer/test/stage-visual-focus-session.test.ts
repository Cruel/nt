import { afterEach, beforeEach, describe, expect, it, vi } from 'vite-plus/test';
import { useProjectStore } from '@/project/project-store';
import { useCommandStore } from '@/commands/command-store';
import { useDraftDirtyStore } from '@/workbench/draft-dirty-store';
import { useHotspotFocusStore } from '@/components/hotspots/hotspot-focus-store';
import { stageFocusItem } from '@/components/hotspots/stage-visual-focus-items';
import { admitNativeRendererCommandFixture } from '../test-support/native-acknowledged-command-fixture';
import {
  stagePreviewInputsSchema,
  compositionPreviewInputsSchema,
} from '../../shared/focused-preview-contracts';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { defaultRoomData } from '../../shared/project-schema/authoring-rooms';
import {
  captureStageVisualFocus,
  captureStageVisualMasks,
  mergeStageVisualRegions,
  projectStageVisualFocus,
  stageVisualMaskIssue,
  type StageVisualRegion,
} from '@/components/hotspots/stage-visual-focus-session';

const imageRef = (id: string) => ({ $ref: { collection: 'assets' as const, id } });
const region: StageVisualRegion = {
  id: 'triangle',
  shape: 'polygon',
  polygon: [
    [0, 0],
    [1, 0],
    [0, 1],
  ],
};
const mask: StageVisualRegion = {
  id: 'masked',
  shape: 'bounds',
  alphaMask: imageRef('mask'),
  maskMode: 'indexed',
  maskIndex: 3,
};
const origin = { stageId: 'stage', nodePath: ['group', 'visual'] };

function fixture() {
  const project = createAuthoringProject();
  for (const id of ['image', 'mask']) {
    project.assets[id] = {
      id,
      label: id,
      data: {
        kind: 'image',
        aliases: [],
        source: { type: 'project-file', path: `assets/${id}.png` },
        sampling: 'nearest',
        contentHash: `sha256:${'a'.repeat(64)}`,
        imageMetadata: { width: 32, height: 32, orientation: 1, hasAlpha: true },
      },
    };
  }
  project.stages.stage = {
    id: 'stage',
    label: 'Stage',
    data: {
      kind: 'stage',
      space: 'canvas-2d',
      nodes: [
        {
          id: 'group',
          children: [
            {
              id: 'visual',
              visual: { kind: 'image', image: imageRef('image') },
              bounds: { x: 0, y: 0, width: 100, height: 100 },
              inputRegions: [region],
            },
          ],
        },
      ],
    },
  };
  return project;
}

describe('standalone Stage Visual Focus projection', () => {
  it('projects polygon and indexed mask edits without mutating the project or legacy owners', () => {
    const project = fixture();
    const before = structuredClone(project);
    const baseline = captureStageVisualFocus(project, origin)!;
    const draft = [{ ...region, hitTolerance: 6 }, mask];
    const projection = projectStageVisualFocus(
      project,
      baseline,
      draft,
      captureStageVisualMasks(project, draft),
    );
    expect(projection.ok).toBe(true);
    if (!projection.ok) throw new Error(projection.reason);
    expect(projection.nodes[0]?.children?.[0]?.inputRegions).toEqual(draft);
    expect(project).toEqual(before);
  });

  it('merges disjoint tolerance, mask, highlight and semantic edits and refuses conflicting edits', () => {
    const base = { ...mask, hitTolerance: 1, highlight: { kind: 'default' as const } };
    const draft = { ...base, hitTolerance: 8, highlight: { kind: 'none' as const } };
    const latest = { ...base, maskIndex: 7, inputOrder: 3 };
    expect(mergeStageVisualRegions([base], [draft], [latest])).toEqual([
      { ...latest, hitTolerance: 8, highlight: { kind: 'none' } },
    ]);
    expect(mergeStageVisualRegions([base], [draft], [{ ...latest, hitTolerance: 2 }])).toBeNull();
    expect(mergeStageVisualRegions([base], [draft], [])).toBeNull();
    expect(mergeStageVisualRegions([base], [], [latest])).toBeNull();
    expect(mergeStageVisualRegions([base], [draft], [draft])).toEqual([draft]);
  });

  it('rejects a changed Visual or mask source, including a newly bound mask', () => {
    const project = fixture();
    const baseline = captureStageVisualFocus(project, origin)!;
    const draft = [region, mask];
    const maskSources = captureStageVisualMasks(project, draft);
    project.assets.mask!.data.contentHash = 'changed';
    expect(projectStageVisualFocus(project, baseline, draft, maskSources)).toEqual({
      ok: false,
      reason: 'stale-mask',
    });
    expect(captureStageVisualMasks(project, draft, maskSources)).toEqual(maskSources);
    project.assets.image!.data.contentHash = 'changed';
    expect(projectStageVisualFocus(project, baseline, draft, maskSources)).toEqual({
      ok: false,
      reason: 'stale-source',
    });
  });

  it('diagnoses non-Nearest indexed masks without rewriting Asset sampling', () => {
    const project = fixture();
    const baseline = captureStageVisualFocus(project, origin)!;
    project.assets.mask!.data.sampling = 'linear';
    expect(stageVisualMaskIssue(project, mask)).toBe('indexed-requires-nearest');
    expect(
      projectStageVisualFocus(project, baseline, [mask], captureStageVisualMasks(project, [mask])),
    ).toEqual({ ok: false, reason: 'invalid-region' });
    expect(project.assets.mask!.data.sampling).toBe('linear');
  });

  it('preserves the existing unnamed Input Region representation', () => {
    const project = fixture();
    const visual = project.stages.stage!.data.nodes[0]!.children![0]!;
    delete visual.inputRegions;
    visual.inputRegion = { shape: 'bounds' };
    const baseline = captureStageVisualFocus(project, origin)!;
    const result = projectStageVisualFocus(
      project,
      baseline,
      [{ id: 'visual', shape: 'bounds', hitTolerance: 2 }],
      {},
    );
    expect(result.ok).toBe(true);
    if (!result.ok) throw new Error(result.reason);
    expect(result.nodes[0]?.children?.[0]?.inputRegion).toEqual({
      shape: 'bounds',
      hitTolerance: 2,
    });
    expect(result.nodes[0]?.children?.[0]?.inputRegions).toBeUndefined();
  });
});

describe('Stage Focus transaction', () => {
  const resolveProjectOriginalAssetUrl =
    vi.fn<typeof window.noveltea.resolveProjectOriginalAssetUrl>();

  beforeEach(() => {
    resolveProjectOriginalAssetUrl.mockReset().mockResolvedValue({
      ok: true,
      url: 'noveltea-asset://source/session/logo',
      contentHash: `sha256:${'0'.repeat(64)}`,
      byteSize: 1,
    });
    vi.stubGlobal('window', { noveltea: { resolveProjectOriginalAssetUrl } });
    useProjectStore.getState().clearProject();
    useCommandStore.getState().resetCommandHistory();
    useDraftDirtyStore.getState().resetDraftDirty();
    useHotspotFocusStore.setState({ sessionsByTabId: {}, rememberedViewsByTarget: {} });
  });

  afterEach(() => {
    vi.unstubAllGlobals();
  });

  it('rejects a changed physical mask even when its authored metadata is unchanged', async () => {
    const project = fixture();
    admitNativeRendererCommandFixture(project);
    const focus = useHotspotFocusStore.getState();
    let changed = false;
    resolveProjectOriginalAssetUrl.mockImplementation(async (_session, assetId) => ({
      ok: true,
      url: `noveltea-asset://source/test/${assetId}`,
      byteSize: 10,
      contentHash: `sha256:${(changed && assetId === 'mask' ? 'b' : 'a').repeat(64)}`,
    }));
    expect(focus.startStageVisual('stage-tab', origin)).toBe(true);
    focus.add('stage-tab', stageFocusItem(mask, captureStageVisualFocus(project, origin)!.bounds));
    changed = true;
    expect(await focus.commit('stage-tab')).toBe(false);
    expect(useCommandStore.getState().history.entries).toHaveLength(0);
  });

  it('keeps staged mask and tolerance changes local, then commits one owning Stage undo unit', async () => {
    const project = fixture();
    admitNativeRendererCommandFixture(project);
    const focus = useHotspotFocusStore.getState();
    expect(focus.startStageVisual('stage-tab', origin)).toBe(true);
    const baseline = captureStageVisualFocus(project, origin)!;
    focus.setStageRegion('stage-tab', { ...region, hitTolerance: 12 });
    focus.add('stage-tab', stageFocusItem(mask, baseline.bounds));
    focus.undo('stage-tab');
    expect(
      useHotspotFocusStore.getState().sessionsByTabId['stage-tab']?.history.present,
    ).toHaveLength(1);
    focus.redo('stage-tab');
    expect(
      useProjectStore.getState().admittedProject?.stages.stage?.data.nodes[0]?.children?.[0]
        ?.inputRegions,
    ).toEqual([region]);
    expect(useCommandStore.getState().history.entries).toHaveLength(0);
    expect(await focus.commit('stage-tab')).toBe(true);
    expect(useCommandStore.getState().history.entries).toHaveLength(1);
    expect(
      useProjectStore.getState().admittedProject?.stages.stage?.data.nodes[0]?.children?.[0]
        ?.inputRegions,
    ).toEqual([{ ...region, hitTolerance: 12 }, mask]);
    expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
    expect(
      useProjectStore.getState().admittedProject?.stages.stage?.data.nodes[0]?.children?.[0]
        ?.inputRegions,
    ).toEqual([region]);
    expect(focus.startStageVisual('stage-tab', origin)).toBe(true);
    focus.setStageRegion('stage-tab', { ...region, hitTolerance: 32 });
    expect(focus.discard('stage-tab')).toBe(true);
    expect(
      useProjectStore.getState().admittedProject?.stages.stage?.data.nodes[0]?.children?.[0]
        ?.inputRegions,
    ).toEqual([region]);
  });

  it('admits ephemeral regions only for standalone Stage preview inputs', () => {
    const inputs = {
      displayPreference: { mode: 'project' },
      sampleTimeMs: 0,
      hotspotFocus: {
        nodePath: origin.nodePath,
        storage: 'named',
        regions: [region, mask],
        selectedRegion: 'masked',
      },
    };
    expect(stagePreviewInputsSchema.safeParse(inputs).success).toBe(true);
    expect(compositionPreviewInputsSchema.safeParse(inputs).success).toBe(false);
  });

  it('commits polygon, mask and tolerance edits to a Room-owned Stage and preserves its standalone namesake', async () => {
    const project = fixture();
    const original = structuredClone(project.stages.stage!.data);
    project.rooms.hall = {
      id: 'hall',
      label: 'Hall',
      data: {
        ...defaultRoomData('Hall'),
        stages: [
          { inline: { id: 'stage', space: 'canvas-2d', nodes: structuredClone(original.nodes) } },
        ],
      },
    };
    admitNativeRendererCommandFixture(project);
    const inlineOrigin = { ...origin, stageId: 'room:hall:stage' };
    const focus = useHotspotFocusStore.getState();
    expect(focus.startStageVisual('room-tab', inlineOrigin)).toBe(true);
    focus.setStageRegion('room-tab', { ...region, hitTolerance: 12 });
    focus.add(
      'room-tab',
      stageFocusItem(mask, captureStageVisualFocus(project, inlineOrigin)!.bounds),
    );
    expect(await focus.commit('room-tab')).toBe(true);
    const current = useProjectStore.getState().admittedProject!;
    expect(captureStageVisualFocus(current, inlineOrigin)?.regions).toEqual([
      { ...region, hitTolerance: 12 },
      mask,
    ]);
    expect(current.stages.stage!.data).toEqual(original);
    expect(useCommandStore.getState().history.entries.at(-1)?.originSaveUnitId).toBe(
      'record:rooms:hall',
    );
    expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
    expect(
      captureStageVisualFocus(useProjectStore.getState().admittedProject!, inlineOrigin)?.regions,
    ).toEqual([region]);
  });
});
