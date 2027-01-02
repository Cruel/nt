import { describe, expect, it } from 'vite-plus/test';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { assetDataFromImportMetadata } from '../../shared/project-schema/authoring-assets';
import { defaultLayoutData } from '../../shared/project-schema/authoring-layouts';
import { defaultRoomData } from '../../shared/project-schema/authoring-rooms';
import {
  stageNodeSchema,
  type StageData,
  type StageNodeData,
} from '../../shared/project-schema/authoring-spatial';
import { attachmentViolations } from '../../shared/project-schema/stage-node-attachments';
import {
  buildPresetStageNode,
  eligibleRecordsForPreset,
  inferStageNodeBadges,
  inferStageNodePrimaryType,
  resolveExplorerDropPreset,
  stageNodePresetCategoriesForSpace,
  type StageNodePresetId,
} from '@/editors/stages/stage-node-presets';
import {
  canMoveNode,
  duplicateNodeInTree,
  findExternalRoomReferences,
  moveNodeInTree,
  renameNodeInTree,
  rewriteSameRecordReferences,
  validateStageNodeRename,
} from '@/editors/stages/stage-tree-refactoring';

function makeFixtureProject() {
  const project = createAuthoringProject();
  project.assets.poster = {
    id: 'poster',
    label: 'Poster Image',
    data: assetDataFromImportMetadata({
      kind: 'image',
      projectRelativePath: 'assets/images/poster.png',
      extension: '.png',
      mimeType: 'image/png',
      contentHash: 'sha256:' + 'a'.repeat(64),
      imageMetadata: { width: 800, height: 400, hasAlpha: true, orientation: 1 },
    }),
  };
  project.assets['hero-model'] = {
    id: 'hero-model',
    label: 'Hero Model',
    data: assetDataFromImportMetadata({
      kind: 'model',
      projectRelativePath: 'assets/models/hero.glb',
      extension: '.glb',
      mimeType: 'model/gltf-binary',
      contentHash: 'sha256:' + 'b'.repeat(64),
      imageMetadata: null,
    }),
  };
  project.assets['clip-video'] = {
    id: 'clip-video',
    label: 'Clip Video',
    data: assetDataFromImportMetadata({
      kind: 'video',
      projectRelativePath: 'assets/video/clip.mp4',
      extension: '.mp4',
      mimeType: 'video/mp4',
      contentHash: 'sha256:' + 'c'.repeat(64),
      imageMetadata: null,
    }),
  };
  project.animations.walk = {
    id: 'walk',
    label: 'Walk Cycle',
    data: {
      kind: 'animation',
      canvas: { width: 200, height: 400 },
      defaultMotionId: 'loop',
      motions: [
        {
          id: 'loop',
          kind: 'sprite-sequence',
          frames: [{ image: { $ref: { collection: 'assets', id: 'poster' } }, durationMs: 100 }],
          markers: [],
        },
      ],
    },
  };
  project.animations['intro-video'] = {
    id: 'intro-video',
    label: 'Intro Video',
    data: {
      kind: 'animation',
      canvas: { width: 640, height: 360 },
      defaultMotionId: 'play',
      motions: [
        {
          id: 'play',
          kind: 'video',
          video: { $ref: { collection: 'assets', id: 'clip-video' } },
          markers: [],
        },
      ],
    },
  };
  project.layouts.hud = {
    id: 'hud',
    label: 'HUD Layout',
    data: defaultLayoutData('hud'),
  };
  project.compositions['comp-a'] = {
    id: 'comp-a',
    label: 'Comp A',
    data: {
      kind: 'composition',
      nodes: [
        {
          id: 'nested',
          composition: { $ref: { collection: 'compositions', id: 'comp-b' } },
        },
      ],
    },
  };
  project.compositions['comp-b'] = {
    id: 'comp-b',
    label: 'Comp B',
    data: { kind: 'composition', nodes: [{ id: 'leaf' }] },
  };
  project.compositions['comp-c'] = {
    id: 'comp-c',
    label: 'Comp C',
    data: { kind: 'composition', nodes: [] },
  };
  return project;
}

describe('stage-node-presets', () => {
  it('filters categories and presets strictly by coordinate space and emits schema-valid nodes', () => {
    const project = makeFixtureProject();
    const canvasCategories = stageNodePresetCategoriesForSpace('canvas-2d');
    const worldCategories = stageNodePresetCategoriesForSpace('world-3d');

    expect(canvasCategories.map((c) => c.id)).toEqual([
      'basic',
      'visuals',
      'cameras',
      'interaction',
    ]);
    expect(worldCategories.map((c) => c.id)).toEqual([
      'basic',
      'visuals',
      'objects-3d',
      'lights',
      'cameras',
      'interaction',
    ]);

    const canvasPresetIds = canvasCategories.flatMap((c) => c.presets.map((p) => p.id));
    expect(canvasPresetIds).toContain('canvas-layout');
    expect(canvasPresetIds).toContain('camera-2d');
    expect(canvasPresetIds).not.toContain('model');
    expect(canvasPresetIds).not.toContain('light-directional');
    expect(canvasPresetIds).not.toContain('camera-perspective');

    const worldPresetIds = worldCategories.flatMap((c) => c.presets.map((p) => p.id));
    expect(worldPresetIds).toContain('layout-panel-3d');
    expect(worldPresetIds).toContain('light-hemisphere');
    expect(worldPresetIds).toContain('camera-orthographic');
    expect(worldPresetIds).not.toContain('canvas-layout');
    expect(worldPresetIds).not.toContain('camera-2d');

    const refByPicker: Record<string, string> = {
      image: 'poster',
      animation: 'walk',
      video: 'clip-video',
      model: 'hero-model',
      composition: 'comp-c',
      layout: 'hud',
    };

    for (const [space, categories] of [
      ['canvas-2d', canvasCategories] as const,
      ['world-3d', worldCategories] as const,
    ]) {
      for (const category of categories) {
        for (const preset of category.presets) {
          const node = buildPresetStageNode({
            presetId: preset.id as StageNodePresetId,
            space,
            siblingIds: [],
            allNodes: [],
            project,
            referenceId: preset.pickerKind ? refByPicker[preset.pickerKind] : undefined,
          });
          expect(stageNodeSchema.safeParse(node).success).toBe(true);
          expect(attachmentViolations(space, node)).toEqual([]);
        }
      }
    }
  });

  it('places Video Assets without Animations and fits known source dimensions', () => {
    const project = makeFixtureProject();
    project.animations = {};
    expect(eligibleRecordsForPreset(project, 'video').map((item) => item.id)).toEqual([
      'clip-video',
    ]);
    expect(
      resolveExplorerDropPreset(
        project,
        { collection: 'assets', id: 'clip-video', projectInstanceId: 'test' },
        'canvas-2d',
      ),
    ).toEqual({ presetId: 'video', referenceId: 'clip-video' });
    const node = buildPresetStageNode({
      presetId: 'video',
      space: 'canvas-2d',
      siblingIds: [],
      allNodes: [],
      project,
      referenceId: 'clip-video',
      videoDimensions: { width: 3840, height: 2160 },
    });
    expect(node.bounds).toEqual({ x: -960, y: -540, width: 1920, height: 1080 });
    expect(node.visual).toMatchObject({
      kind: 'video',
      startMs: 0,
      endMs: null,
      autoplay: true,
      speed: 1,
      loop: true,
    });
  });

  it('allows direct video on a flat World visual and rejects conflicting attachments and invalid trims', () => {
    const project = makeFixtureProject();
    project.animations = {};
    const node = buildPresetStageNode({
      presetId: 'video',
      space: 'world-3d',
      siblingIds: ['clip-video'],
      allNodes: [],
      project,
      referenceId: 'clip-video',
      videoDimensions: { width: 540, height: 1080 },
    });
    expect(node.id).not.toBe('clip-video');
    expect(node.bounds).toEqual({ x: -0.25, y: -0.5, width: 0.5, height: 1 });
    expect(attachmentViolations('world-3d', node)).toEqual([]);
    expect(attachmentViolations('world-3d', { ...node, mesh: { primitive: 'plane' } })).not.toEqual(
      [],
    );
    expect(
      attachmentViolations('world-3d', {
        ...node,
        composition: { $ref: { collection: 'compositions', id: 'comp-a' } },
      }),
    ).not.toEqual([]);
    const trimmed = {
      ...node,
      visual: {
        ...node.visual,
        startMs: 120,
        endMs: 240,
        autoplay: false,
        speed: 0.5,
        loop: false,
      },
    };
    expect(stageNodeSchema.parse(JSON.parse(JSON.stringify(trimmed)))).toMatchObject(trimmed);
    for (const invalid of [{ endMs: 120 }, { speed: 0 }, { loop: undefined }, { animation: null }])
      expect(
        stageNodeSchema.safeParse({ ...trimmed, visual: { ...trimmed.visual, ...invalid } })
          .success,
      ).toBe(false);
  });

  it('builds compound 3D Layout Panel with plane mesh, unique layoutSurface, and rect inputRegion', () => {
    const project = makeFixtureProject();
    const existing: StageNodeData[] = [
      {
        id: 'hud',
        mesh: { primitive: 'plane', size: [1, 1, 1] },
        layoutSurface: {
          layout: { $ref: { collection: 'layouts', id: 'hud' } },
          surface: 'hud',
          width: 512,
          height: 512,
        },
      },
    ];
    const node = buildPresetStageNode({
      presetId: 'layout-panel-3d',
      space: 'world-3d',
      siblingIds: ['hud'],
      allNodes: existing,
      project,
      referenceId: 'hud',
    });
    expect(node.id).toBe('hud-2');
    expect(node.mesh).toEqual({ primitive: 'plane', size: [1, 1, 1] });
    expect(node.layoutSurface).toEqual({
      layout: { $ref: { collection: 'layouts', id: 'hud' } },
      surface: 'hud-2',
      width: 512,
      height: 512,
    });
    expect(node.inputRegion).toEqual({
      shape: 'rect',
      rect: { x: -0.5, y: -0.5, width: 1, height: 1 },
    });
    expect(attachmentViolations('world-3d', node)).toEqual([]);
  });

  it('uses aspect-preserving bounds for images and animations and filters circular Compositions', () => {
    const project = makeFixtureProject();
    const img2d = buildPresetStageNode({
      presetId: 'image',
      space: 'canvas-2d',
      siblingIds: [],
      allNodes: [],
      project,
      referenceId: 'poster',
    });
    expect(img2d.bounds).toEqual({ x: -400, y: -200, width: 800, height: 400 });

    const anim3d = buildPresetStageNode({
      presetId: 'animation',
      space: 'world-3d',
      siblingIds: [],
      allNodes: [],
      project,
      referenceId: 'walk',
    });
    expect(anim3d.bounds).toEqual({ x: -0.25, y: -0.5, width: 0.5, height: 1 });

    // comp-a mounts comp-b, so inside comp-b neither comp-b nor comp-a is eligible.
    const eligibleForCompB = eligibleRecordsForPreset(project, 'composition', {
      collection: 'compositions',
      recordId: 'comp-b',
    });
    expect(eligibleForCompB.map((o) => o.id)).toEqual(['comp-c']);

    // Video picker lists Video Assets directly.
    const videos = eligibleRecordsForPreset(project, 'video');
    expect(videos.map((o) => o.id)).toEqual(['clip-video']);
  });

  it('infers primary types, secondary badges, and explorer drop eligibility', () => {
    const project = makeFixtureProject();
    const stage: StageData = {
      kind: 'stage',
      space: 'world-3d',
      nodes: [
        { id: 'cam', camera: { projection: 'perspective-3d' } },
        {
          id: 'panel',
          mesh: { primitive: 'plane' },
          layoutSurface: {
            layout: { $ref: { collection: 'layouts', id: 'hud' } },
            surface: 'hud',
            width: 512,
            height: 512,
          },
          inputRegion: { shape: 'rect', rect: { x: -0.5, y: -0.5, width: 1, height: 1 } },
          controller: { script: { $ref: { collection: 'scripts', id: 'main' } } },
        },
      ],
      outputs: [
        { camera: { compositionInstances: [], terminal: ['cam'] }, target: { kind: 'viewport' } },
      ],
    };

    expect(inferStageNodePrimaryType(stage.nodes[0]!, project)).toBe('camera');
    expect(inferStageNodeBadges(stage.nodes[0]!, ['cam'], stage)).toEqual({
      activeOutputCamera: true,
      controller: false,
      inputRegionCount: 0,
    });
    expect(inferStageNodePrimaryType(stage.nodes[1]!, project)).toBe('layout-panel-3d');
    expect(inferStageNodeBadges(stage.nodes[1]!, ['panel'], stage)).toEqual({
      activeOutputCamera: false,
      controller: true,
      inputRegionCount: 1,
    });

    const modelDrop = {
      projectInstanceId: 'p1',
      collection: 'assets' as const,
      id: 'hero-model',
    };
    expect(resolveExplorerDropPreset(project, modelDrop, 'world-3d')).toEqual({
      presetId: 'model',
      referenceId: 'hero-model',
    });
    expect('error' in resolveExplorerDropPreset(project, modelDrop, 'canvas-2d')).toBe(true);
  });
});

describe('stage-tree-refactoring', () => {
  it('rewrites all same-record path references atomically on rename and reparent', () => {
    const stage: StageData = {
      kind: 'stage',
      space: 'world-3d',
      nodes: [
        {
          id: 'rig',
          children: [
            { id: 'cam', camera: { projection: 'perspective-3d' } },
            { id: 'slot-anchor', anchor: true },
          ],
        },
        {
          id: 'hero',
          model: {
            asset: { $ref: { collection: 'assets', id: 'hero-model' } },
            gaze: {
              kind: 'stageNode',
              address: { compositionInstances: [], terminal: ['rig', 'cam'] },
            },
            ik: [
              {
                binding: { limb: 'rightArm' },
                target: {
                  kind: 'stageNode',
                  address: { compositionInstances: [], terminal: ['rig', 'slot-anchor'] },
                },
              },
            ],
          },
        },
        {
          id: 'drop',
          dropSurface: {
            kind: 'world-slots',
            slots: [{ anchor: { compositionInstances: [], terminal: ['rig', 'slot-anchor'] } }],
          },
        },
        { id: 'container' },
      ],
      outputs: [
        {
          camera: { compositionInstances: [], terminal: ['rig', 'cam'] },
          target: { kind: 'viewport' },
        },
      ],
      cast: [
        {
          id: 'hero-cast',
          node: ['rig', 'slot-anchor'],
          character: { $ref: { collection: 'characters', id: 'alice' } },
          condition: { kind: 'always' },
        },
      ],
      motionTracks: [
        {
          id: 'pan',
          durationMs: 1000,
          root: {
            type: 'stagger',
            durationMs: 1000,
            stepMs: 100,
            targets: [['rig', 'cam']],
            children: [
              {
                type: 'keyframes',
                durationMs: 1000,
                target: ['rig', 'cam'],
                property: 'position',
                frames: [{ timeMs: 0, value: [0, 0, 0] }],
              },
            ],
          },
        },
      ],
    };

    stage.outputs?.push({
      camera: { compositionInstances: [], terminal: ['rig', 'cam'] },
      target: {
        kind: 'surface',
        surface: 'monitor',
        scale: 0.5,
        exclude: [{ compositionInstances: [], terminal: ['rig', 'slot-anchor'] }],
      },
    });

    // Rename parent `rig` -> `camera-rig` and verify every descendant reference updates.
    const renamedNodes = renameNodeInTree(stage.nodes, ['rig'], 'camera-rig');
    const afterRename = rewriteSameRecordReferences(stage, renamedNodes, ['rig'], ['camera-rig']);
    expect(afterRename.outputs?.[0]?.camera.terminal).toEqual(['camera-rig', 'cam']);
    expect(afterRename.outputs?.[1]?.target).toEqual({
      kind: 'surface',
      surface: 'monitor',
      scale: 0.5,
      exclude: [{ compositionInstances: [], terminal: ['camera-rig', 'slot-anchor'] }],
    });
    expect(afterRename.cast?.[0]?.node).toEqual(['camera-rig', 'slot-anchor']);
    expect(afterRename.motionTracks?.[0]?.root).toMatchObject({
      targets: [['camera-rig', 'cam']],
      children: [{ target: ['camera-rig', 'cam'] }],
    });
    expect(afterRename.nodes[1]?.model?.gaze).toMatchObject({
      address: { terminal: ['camera-rig', 'cam'] },
    });
    expect(afterRename.nodes[1]?.model?.ik?.[0]?.target).toMatchObject({
      address: { terminal: ['camera-rig', 'slot-anchor'] },
    });
    expect(afterRename.nodes[2]?.dropSurface).toMatchObject({
      slots: [{ anchor: { terminal: ['camera-rig', 'slot-anchor'] } }],
    });

    // Reparent `camera-rig` under `container`.
    const moved = moveNodeInTree(afterRename.nodes, ['camera-rig'], ['container'], 0);
    const afterMove = rewriteSameRecordReferences(
      afterRename,
      moved.nodes,
      ['camera-rig'],
      moved.newPath,
    );
    expect(moved.newPath).toEqual(['container', 'camera-rig']);
    expect(afterMove.outputs?.[0]?.camera.terminal).toEqual(['container', 'camera-rig', 'cam']);
    expect(afterMove.cast?.[0]?.node).toEqual(['container', 'camera-rig', 'slot-anchor']);
  });

  it('validates renames, blocks cycles, duplicates recursively with unique IDs, and detects external Rooms', () => {
    const nodes: StageNodeData[] = [
      { id: 'cam', camera: { projection: 'canvas-2d' } },
      {
        id: 'group',
        children: [{ id: 'child', anchor: true }],
      },
    ];
    expect(validateStageNodeRename(nodes, ['cam'], 'inherit')).toEqual({
      ok: false,
      reason: 'reserved-camera-id',
    });
    expect(validateStageNodeRename(nodes, ['cam'], 'group')).toEqual({
      ok: false,
      reason: 'duplicate-id',
    });
    expect(validateStageNodeRename(nodes, ['cam'], 'Bad_ID')).toEqual({
      ok: false,
      reason: 'invalid-id',
    });
    expect(validateStageNodeRename(nodes, ['cam'], 'main-cam')).toEqual({ ok: true });

    expect(canMoveNode(['group'], ['group', 'child'])).toBe(false);
    expect(canMoveNode(['group'], ['cam'])).toBe(true);

    const dup = duplicateNodeInTree(nodes, ['group']);
    expect(dup.newPath).toEqual(['group-2']);
    expect(dup.nodes[2]).toMatchObject({
      id: 'group-2',
      children: [{ id: 'child-2', anchor: true }],
    });

    const project = makeFixtureProject();
    project.rooms.foyer = {
      id: 'foyer',
      label: 'Foyer',
      data: {
        ...defaultRoomData(),
        stages: [
          {
            slotId: 'main',
            stage: { $ref: { collection: 'stages', id: 'hall' } },
            camera: 'cam',
            slotClaims: [{ node: ['group', 'child'], placementId: 'table' }],
            signalBindings: [
              {
                instance: { compositionInstances: [['group']], terminal: ['btn'] },
                signalId: 'clicked',
                target: { kind: 'exit', id: 'north' },
              },
            ],
          },
        ],
      },
    };
    const camWarnings = findExternalRoomReferences(project, 'hall', ['cam'], ['main-cam'], nodes);
    expect(camWarnings).toEqual([{ roomId: 'foyer', roomLabel: 'Foyer', fields: ['camera'] }]);

    const groupWarnings = findExternalRoomReferences(
      project,
      'hall',
      ['group'],
      ['renamed-group'],
      nodes,
    );
    expect(groupWarnings).toEqual([
      { roomId: 'foyer', roomLabel: 'Foyer', fields: ['slotClaims', 'signalBindings'] },
    ]);
  });
});
