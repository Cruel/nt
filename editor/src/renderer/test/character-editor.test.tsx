import {
  admitNativeRendererCommandFixture,
  holdFirstNativeProjectPatch,
} from '../test-support/native-acknowledged-command-fixture';
import { beforeEach, describe, expect, it, vi } from 'vite-plus/test';
import { act, fireEvent, render, screen, waitFor, within } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { CharacterEditor } from '@/editors/characters/CharacterEditor';
import { useCommandStore } from '@/commands/command-store';
import { projectEdits } from '@/commands/project-editing';
import { useProjectStore } from '@/project/project-store';
import { clearWorkbenchTabStates } from '@/workbench/workbench-tab-state';
import type { WorkbenchTab } from '@/workbench/workbench-types';
import {
  createAuthoringProject,
  isAuthoringProject,
} from '../../shared/project-schema/authoring-project';
import {
  defaultCharacterData,
  parseCharacterData,
} from '../../shared/project-schema/authoring-characters';
import { defaultRoomData } from '../../shared/project-schema/authoring-rooms';
import type { CharacterPreviewInputs } from '../../shared/focused-preview-contracts';
import { createCharacterProfile } from '@/project/character-operations';

vi.mock('@/preview/DerivedPreviewPane', () => ({
  DerivedPreviewPane: ({
    root,
    inputs,
  }: {
    root?: { kind: string };
    inputs?: CharacterPreviewInputs;
  }) => (
    <div
      data-testid="character-derived-preview"
      data-preview-kind={root?.kind ?? 'legacy'}
      data-inputs={JSON.stringify(inputs)}
    />
  ),
}));

const tab: WorkbenchTab = {
  id: 'tab:character-detail:characters:iris',
  title: 'Iris',
  editorType: 'character-detail',
  resource: {
    kind: 'record',
    stableId: 'record:characters:iris',
    collection: 'characters',
    entityId: 'iris',
  },
};

beforeEach(() => {
  useCommandStore.getState().resetCommandHistory();
  useProjectStore.getState().clearProject();
  clearWorkbenchTabStates();
});

describe('CharacterEditor', () => {
  it('creates a Model profile and routes the selected default to native preview', async () => {
    const project = createAuthoringProject();
    project.characters.iris = { id: 'iris', label: 'Iris', data: defaultCharacterData('Iris') };
    project.assets.hero = {
      id: 'hero',
      label: 'Hero',
      data: {
        kind: 'model',
        source: { type: 'project-file', path: 'assets/models/hero.glb' },
        aliases: [],
        imageMetadata: null,
      },
    };
    admitNativeRendererCommandFixture(project);
    Object.defineProperty(window.noveltea, 'nativeProjectInspectModelAsset', {
      configurable: true,
      value: vi.fn(async () => ({
        ok: true,
        diagnostics: [],
        model: {
          sourceRevision: 'sha256:' + 'a'.repeat(64),
          defaultScene: 0,
          scenes: [{ name: 'Main', roots: [] }],
          nodes: [],
          clips: [],
          cameras: [],
          materials: [],
          images: [],
          dependencies: [],
          bindings: [],
        },
      })),
    });
    render(<CharacterEditor tab={tab} />);
    expect(screen.getByTestId('character-derived-preview')).toHaveAttribute(
      'data-preview-kind',
      'legacy',
    );
    fireEvent.change(screen.getByLabelText('New profile type'), { target: { value: 'model-3d' } });
    await waitFor(() => expect(screen.getByRole('button', { name: 'Add Profile' })).toBeEnabled());
    fireEvent.click(screen.getByRole('button', { name: 'Add Profile' }));
    const read = () =>
      parseCharacterData(useProjectStore.getState().admittedProject!.characters.iris!.data)!;
    await waitFor(() =>
      expect(read().profiles[1]).toMatchObject({
        kind: 'model-3d',
        asset: { $ref: { id: 'hero' } },
        defaultPoseId: 'default',
      }),
    );
    const historyBeforeAudition = useCommandStore.getState().history.entries.length;
    fireEvent.change(screen.getByLabelText('Preview profile'), { target: { value: 'profile' } });
    await waitFor(() =>
      expect(screen.getByTestId('character-derived-preview')).toHaveAttribute(
        'data-preview-kind',
        'character-preview',
      ),
    );
    fireEvent.change(screen.getByLabelText('Speech preview level'), { target: { value: '0.7' } });
    const previewInputs = JSON.parse(
      screen.getByTestId('character-derived-preview').getAttribute('data-inputs')!,
    );
    expect(previewInputs).toMatchObject({ profileId: 'profile', speechPreviewLevel: 0.7 });
    expect(previewInputs.framing).toBeUndefined();
    expect(read().defaults.profileId).toBe('stage');
    expect(useCommandStore.getState().history.entries).toHaveLength(historyBeforeAudition);
    fireEvent.click(screen.getByRole('button', { name: 'Reset preview' }));
    expect(screen.getByTestId('character-derived-preview')).toHaveAttribute(
      'data-preview-kind',
      'legacy',
    );
    await act(async () => {
      const request = projectEdits.recordField({
        record: { collection: 'characters', id: 'iris' },
        field: '/defaults/profileId',
        value: 'profile',
        label: 'Select model profile',
      });
      if (request) await projectEdits.execute(request);
    });
    await waitFor(() =>
      expect(screen.getByTestId('character-derived-preview')).toHaveAttribute(
        'data-preview-kind',
        'character-preview',
      ),
    );
    const confirm = vi.spyOn(window, 'confirm').mockReturnValue(true);
    try {
      fireEvent.change(screen.getAllByLabelText('Profile type')[0]!, {
        target: { value: 'layered-2d' },
      });
      await waitFor(() => expect(read().profiles[1]!.kind).toBe('layered-2d'));
      expect(confirm).toHaveBeenCalledOnce();
      await act(async () => expect((await useCommandStore.getState().undoAsync()).ok).toBe(true));
      expect(read().profiles[1]!.kind).toBe('model-3d');
      await act(async () => expect((await useCommandStore.getState().redoAsync()).ok).toBe(true));
      expect(read().profiles[1]!.kind).toBe('layered-2d');
    } finally {
      confirm.mockRestore();
    }
  });
  it('shows a new initial Room selection before native acknowledgment and preserves independent toggles', async () => {
    const project = createAuthoringProject();
    project.characters.iris = { id: 'iris', label: 'Iris', data: defaultCharacterData('Iris') };
    project.rooms.foyer = { id: 'foyer', label: 'Foyer', data: defaultRoomData('Foyer') };
    const native = admitNativeRendererCommandFixture(project);
    const held = holdFirstNativeProjectPatch();
    render(<CharacterEditor tab={tab} />);
    const location = within(screen.getByText('Location').parentElement!).getByRole('combobox');
    const user = userEvent.setup();
    await user.click(location);
    await user.click(await screen.findByRole('option', { name: /Foyer \(foyer\)/u }));
    await waitFor(() => expect(held.isHeld()).toBe(true));
    const enabled = screen.getByRole('checkbox', { name: 'Enabled' });
    fireEvent.click(enabled);
    expect(location).toHaveTextContent('Foyer');
    expect(enabled).not.toBeChecked();
    expect(native.patch).not.toHaveBeenCalled();
    await act(async () => held.release());
    await waitFor(() => {
      const doc = useProjectStore.getState().document;
      expect(isAuthoringProject(doc)).toBe(true);
      if (!isAuthoringProject(doc)) return;
      const character = parseCharacterData(doc.characters.iris?.data);
      expect(character?.initialWorldState).toMatchObject({
        location: { kind: 'room', room: { $ref: { collection: 'rooms', id: 'foyer' } } },
        enabled: false,
      });
    });
    expect(native.patch).toHaveBeenCalledTimes(2);
  });
  it('keeps Character inventory additions and label edits immediate during delayed native acknowledgment', async () => {
    const project = createAuthoringProject();
    project.characters.iris = { id: 'iris', label: 'Iris', data: defaultCharacterData('Iris') };
    const native = admitNativeRendererCommandFixture(project);
    const held = holdFirstNativeProjectPatch();
    render(<CharacterEditor tab={tab} />);

    const inventorySection = screen.getByText('Character Inventories').closest('section')!;
    fireEvent.click(within(inventorySection).getByRole('button', { name: 'Add' }));
    await waitFor(() => expect(held.isHeld()).toBe(true));
    const label = within(inventorySection).getByRole('textbox', { name: 'Inventory label' });
    fireEvent.change(label, { target: { value: 'Backpack' } });
    expect(label).toHaveValue('Backpack');
    expect(within(inventorySection).getByRole('textbox', { name: 'Inventory ID' })).toHaveValue(
      'inventory',
    );
    expect(native.patch).not.toHaveBeenCalled();

    await act(async () => held.release());
    await waitFor(() => {
      const doc = useProjectStore.getState().document;
      expect(isAuthoringProject(doc)).toBe(true);
      if (!isAuthoringProject(doc)) return;
      expect(parseCharacterData(doc.characters.iris?.data)?.inventories).toEqual([
        { id: 'inventory', label: 'Backpack' },
      ]);
    });
    expect(native.patch.mock.calls.length).toBeLessThanOrEqual(2);
  });
  it('keeps Character pose creation and label edits immediate while native is blocked', async () => {
    const project = createAuthoringProject();
    project.characters.iris = { id: 'iris', label: 'Iris', data: defaultCharacterData('Iris') };
    const native = admitNativeRendererCommandFixture(project);
    const held = holdFirstNativeProjectPatch();
    render(<CharacterEditor tab={tab} />);

    fireEvent.click(screen.getByRole('button', { name: 'Add Pose' }));
    await waitFor(() => expect(held.isHeld()).toBe(true));
    const poseDetails = screen.getByDisplayValue('pose').closest('[data-workbench-anchor]');
    expect(poseDetails).not.toBeNull();
    const poseLabel = within(poseDetails as HTMLElement).getByDisplayValue('Pose');
    fireEvent.change(poseLabel, { target: { value: 'Opening pose' } });
    expect(poseLabel).toHaveValue('Opening pose');
    expect(native.patch).not.toHaveBeenCalled();

    await act(async () => held.release());
    await waitFor(() => {
      const doc = useProjectStore.getState().document;
      expect(isAuthoringProject(doc)).toBe(true);
      if (!isAuthoringProject(doc)) return;
      const profile = parseCharacterData(doc.characters.iris?.data)?.profiles.find(
        (entry) => entry.id === 'stage',
      );
      expect(profile?.poses).toEqual(
        expect.arrayContaining([expect.objectContaining({ id: 'pose', label: 'Opening pose' })]),
      );
    });
    expect(native.patch.mock.calls.length).toBeLessThanOrEqual(2);
  });
  it('dispatches command-backed dialogue and pose updates', async () => {
    const project = createAuthoringProject();
    project.characters.iris = { id: 'iris', label: 'Iris', data: defaultCharacterData('Iris') };
    admitNativeRendererCommandFixture(project);

    render(<CharacterEditor tab={tab} />);

    const dialogueName = screen.getAllByDisplayValue('Iris')[1]!;
    fireEvent.change(dialogueName, { target: { value: 'Iris V.' } });

    await waitFor(() => {
      expect(useProjectStore.getState().document).toMatchObject({
        characters: { iris: { data: { dialogue: { name: 'Iris V.' } } } },
      });
    });
    expect(useCommandStore.getState().history.entries.at(-1)?.type).toBe('project.replaceAtPath');
    expect(useCommandStore.getState().history.entries.at(-1)?.patches).toMatchObject([
      { op: 'replace', path: '/characters/iris/data/dialogue/name', value: 'Iris V.' },
    ]);

    fireEvent.click(screen.getByText('Add Pose'));
    await waitFor(() => {
      expect(useProjectStore.getState().document).toMatchObject({
        characters: {
          iris: {
            data: {
              profiles: expect.arrayContaining([
                expect.objectContaining({
                  id: 'stage',
                  poses: expect.arrayContaining([expect.objectContaining({ id: 'pose' })]),
                }),
              ]),
            },
          },
        },
      });
    });
    await waitFor(() => {
      expect(useCommandStore.getState().history.entries.at(-1)?.patches).toMatchObject([
        { op: 'replace', path: '/characters/iris/data/profiles' },
      ]);
    });
  });

  it('selects a named Animation Visual while Gesture audio remains an Asset reference', async () => {
    const project = createAuthoringProject();
    project.assets.frame = {
      id: 'frame',
      label: 'Frame',
      data: {
        kind: 'image',
        source: { type: 'project-file', path: 'images/frame.png' },
        aliases: [],
        imageMetadata: { width: 64, height: 96, hasAlpha: true, orientation: 1 },
      },
    };
    for (const id of ['first', 'second'])
      project.assets[id] = {
        id,
        label: id === 'first' ? 'First' : 'Second',
        data: {
          kind: 'audio',
          source: { type: 'project-file', path: `audio/${id}.ogg` },
          aliases: [],
          imageMetadata: null,
        },
      };
    project.animations.portrait = {
      id: 'portrait',
      label: 'Portrait',
      data: {
        kind: 'animation',
        canvas: { width: 64, height: 96 },
        defaultMotionId: 'idle',
        motions: [
          {
            id: 'idle',
            kind: 'sprite-sequence',
            markers: [],
            frames: [{ image: { $ref: { collection: 'assets', id: 'frame' } }, durationMs: 100 }],
          },
        ],
      },
    };
    const data = defaultCharacterData('Iris');
    data.profiles[0]!.animationClips = [
      { id: 'wave', label: 'Wave', clock: 'gameplay', frames: [{ durationMs: 100, layers: [] }] },
    ];
    data.gestures = [
      {
        id: 'wave',
        label: 'Wave',
        profiles: [
          {
            profileId: 'stage',
            clipId: 'wave',
            cues: [
              {
                kind: 'audio',
                id: 'sound',
                atMs: 0,
                asset: { $ref: { collection: 'assets', id: 'first' } },
                gain: 1,
                pan: 0,
              },
            ],
          },
        ],
      },
    ];
    project.characters.iris = { id: 'iris', label: 'Iris', data };
    admitNativeRendererCommandFixture(project);
    render(<CharacterEditor tab={tab} />);
    const user = userEvent.setup();
    await user.click(
      screen.getByRole('combobox', { name: 'Character pose default layer body Visual' }),
    );
    await user.click(
      await screen.findByRole('option', { name: 'Portrait · idle (animation:portrait:idle)' }),
    );
    await waitFor(() =>
      expect(useProjectStore.getState().document).toMatchObject({
        characters: {
          iris: {
            data: {
              profiles: [
                {
                  poses: [
                    {
                      layers: [
                        {
                          visual: {
                            kind: 'animation',
                            animation: { $ref: { collection: 'animations', id: 'portrait' } },
                            motionId: 'idle',
                            playback: null,
                          },
                        },
                      ],
                    },
                  ],
                },
              ],
            },
          },
        },
      }),
    );
    await user.click(
      screen.getByRole('combobox', { name: 'Character Gesture wave cue sound audio Asset' }),
    );
    await user.click(await screen.findByRole('option', { name: 'Second (second)' }));
    await waitFor(() =>
      expect(useProjectStore.getState().document).toMatchObject({
        characters: {
          iris: {
            data: {
              gestures: [
                {
                  profiles: [
                    { cues: [{ asset: { $ref: { collection: 'assets', id: 'second' } } }] },
                  ],
                },
              ],
            },
          },
        },
      }),
    );
    await waitFor(() =>
      expect(useCommandStore.getState().history.entries.at(-1)?.patches).toMatchObject([
        { op: 'replace', path: '/characters/iris/data/gestures' },
      ]),
    );
  });

  it('authors speaking synchronization and Voice threshold through native history', async () => {
    const project = createAuthoringProject();
    const data = defaultCharacterData('Iris');
    const profile = data.profiles[0]!;
    profile.animationClips = [
      { id: 'talk', label: 'Talk', clock: 'gameplay', frames: [{ durationMs: 100, layers: [] }] },
    ];
    profile.automaticAnimations.speaking = { clipId: 'talk', role: 'body', syncMode: 'auto' };
    project.characters.iris = { id: 'iris', label: 'Iris', data };
    admitNativeRendererCommandFixture(project);
    render(<CharacterEditor tab={tab} />);
    const read = () =>
      parseCharacterData(useProjectStore.getState().admittedProject?.characters.iris?.data)
        ?.profiles[0]?.automaticAnimations.speaking;
    const threshold = within(screen.getByText('Voice RMS threshold').parentElement!).getByRole(
      'spinbutton',
    );
    fireEvent.change(threshold, { target: { value: '0.12' } });
    fireEvent.blur(threshold);
    await waitFor(() => expect(read()).toMatchObject({ voiceThreshold: 0.12 }));
    await act(async () => {
      projectEdits.endFieldSession('/characters/iris/data/profiles');
      await projectEdits.flushField('/characters/iris/data/profiles');
    });
    const sync = within(screen.getByText('Speaking synchronization').parentElement!).getByRole(
      'combobox',
    );
    const user = userEvent.setup();
    await user.click(sync);
    await user.click(await screen.findByRole('option', { name: 'Text only' }));
    await waitFor(() => expect(read()).toMatchObject({ syncMode: 'text', voiceThreshold: 0.12 }));
    expect(threshold).toBeDisabled();
    await act(async () => expect((await useCommandStore.getState().undoAsync()).ok).toBe(true));
    expect(read()).toMatchObject({ syncMode: 'auto', voiceThreshold: 0.12 });
    expect(threshold).toBeEnabled();
    await act(async () => expect((await useCommandStore.getState().redoAsync()).ok).toBe(true));
    expect(read()).toMatchObject({ syncMode: 'text' });
  });

  it('authors shared random-range blink and 3D mouth controls in mixed profiles with history', async () => {
    const project = createAuthoringProject();
    const data = defaultCharacterData('Iris');
    data.profiles[0]!.animationClips = [
      { id: 'blink', label: 'Blink', clock: 'gameplay', frames: [{ durationMs: 100, layers: [] }] },
    ];
    data.profiles[0]!.automaticAnimations.blink = {
      clipId: 'blink',
      role: 'body',
      intervalMs: 3000,
    };
    project.assets.hero = {
      id: 'hero',
      label: 'Hero',
      data: {
        kind: 'model',
        source: { type: 'project-file', path: 'assets/hero.glb' },
        aliases: [],
        imageMetadata: null,
      },
    };
    const model = createCharacterProfile('world', 'World', 'model-3d', 'hero');
    if (model.kind !== 'model-3d') throw new Error('Expected model profile');
    model.automaticAnimations = {
      blink: { morphWeights: { eyes: 1 }, intervalMs: 2000 },
      speaking: { morphWeights: { mouth: 1 } },
    };
    project.characters.iris = {
      id: 'iris',
      label: 'Iris',
      data: { ...data, profiles: [...data.profiles, model] },
    };
    admitNativeRendererCommandFixture(project);
    render(<CharacterEditor tab={tab} />);
    const pane = (id: string) =>
      within(
        document.querySelector<HTMLElement>(`[data-workbench-anchor="character.profile.${id}"]`)!,
      );
    const read = (id: string) =>
      parseCharacterData(
        useProjectStore.getState().admittedProject!.characters.iris!.data,
      )!.profiles.find((profile) => profile.id === id)!;
    const flush = async () => {
      await act(async () => {
        projectEdits.endFieldSession('/characters/iris/data/profiles');
        await projectEdits.flushField('/characters/iris/data/profiles');
      });
    };
    fireEvent.change(pane('stage').getByLabelText('Blink mode'), {
      target: { value: 'random-range' },
    });
    await waitFor(() =>
      expect(read('stage').automaticAnimations.blink).toMatchObject({
        mode: 'random-range',
        minIntervalMs: 3000,
        maxIntervalMs: 3000,
      }),
    );
    await flush();
    fireEvent.change(pane('world').getByLabelText('Blink mode'), {
      target: { value: 'random-range' },
    });
    await waitFor(() =>
      expect(read('world').automaticAnimations.blink).toMatchObject({
        mode: 'random-range',
        minIntervalMs: 2000,
        maxIntervalMs: 2000,
        morphWeights: { eyes: 1 },
      }),
    );
    await flush();
    fireEvent.change(pane('world').getByLabelText('Speaking sync mode'), {
      target: { value: 'voice' },
    });
    await waitFor(() =>
      expect(read('world').automaticAnimations.speaking).toMatchObject({
        syncMode: 'voice',
        morphWeights: { mouth: 1 },
      }),
    );
    await flush();
    await act(async () => expect((await useCommandStore.getState().undoAsync()).ok).toBe(true));
    expect(read('world').automaticAnimations.speaking).not.toHaveProperty('syncMode');
    await act(async () => expect((await useCommandStore.getState().undoAsync()).ok).toBe(true));
    expect(read('world').automaticAnimations.blink).toEqual({
      morphWeights: { eyes: 1 },
      intervalMs: 2000,
    });
    await act(async () => expect((await useCommandStore.getState().undoAsync()).ok).toBe(true));
    expect(read('stage').automaticAnimations.blink).toEqual({
      clipId: 'blink',
      role: 'body',
      intervalMs: 3000,
    });
    for (let i = 0; i < 3; i++)
      await act(async () => expect((await useCommandStore.getState().redoAsync()).ok).toBe(true));
    expect(read('world').automaticAnimations.speaking).toMatchObject({
      syncMode: 'voice',
      morphWeights: { mouth: 1 },
    });
    expect(read('stage').automaticAnimations.blink).toMatchObject({ mode: 'random-range' });
  });

  it('round-trips humanoid Character profile authoring through native history', async () => {
    const project = createAuthoringProject();
    const data = defaultCharacterData('Iris');
    const profile = createCharacterProfile('world', 'World', 'model-3d', 'hero');
    if (profile.kind !== 'model-3d') throw new Error('Expected Model profile');
    project.characters.iris = {
      id: 'iris',
      label: 'Iris',
      data: {
        ...data,
        profiles: [...data.profiles, profile],
        gestures: [{ id: 'wave', label: 'Wave', profiles: [] }],
        idles: [
          {
            id: 'idle',
            label: 'Idle',
            kind: 'bob',
            amplitude: 0.01,
            periodMs: 2000,
            clock: 'gameplay',
          },
        ],
      },
    };
    for (const [id, path] of [
      ['hero', 'hero.vrm'],
      ['dance', 'dance.vrma'],
    ] as const) {
      project.assets[id] = {
        id,
        label: id,
        data: {
          kind: 'model',
          source: { type: 'project-file', path: 'assets/' + path },
          aliases: [],
          imageMetadata: null,
        },
      };
    }
    admitNativeRendererCommandFixture(project);
    const base = {
      sourceRevision: 'sha256:' + 'a'.repeat(64),
      defaultScene: 0,
      scenes: [{ name: 'Main', roots: [0] }],
      nodes: [
        {
          name: 'Root',
          children: [],
          mesh: 0,
          textureMaterials: [],
          camera: null,
          decomposable: true,
        },
      ],
      clips: [],
      cameras: [],
      materials: [],
      images: [],
      dependencies: [],
      bindings: [],
    };
    Object.defineProperty(window.noveltea, 'nativeProjectInspectModelAsset', {
      configurable: true,
      value: vi.fn(async (_session: string, _revision: number, id: string) => ({
        ok: true,
        diagnostics: [],
        model:
          id === 'dance'
            ? {
                ...base,
                animationOnly: true,
                scenes: [],
                vrmaClips: [
                  { name: 'Dance', durationSeconds: 1, hasBoneTracks: true, expressions: [] },
                ],
              }
            : {
                ...base,
                meta: {
                  name: 'Hero',
                  version: '1',
                  authors: [],
                  licenseUrl: 'https://example.com',
                },
                humanoid: { bones: { hips: 0 }, restHipsHeight: 1 },
                expressions: ['blink', 'aa', 'happy'].map((name) => ({
                  name,
                  isBinary: false,
                  morphBindCount: 1,
                  colorBindCount: 0,
                  textureBindCount: 0,
                })),
                springBones: {
                  springCount: 1,
                  jointCount: 1,
                  colliderCount: 0,
                  colliderGroupCount: 0,
                  interactionCount: 0,
                },
              },
      })),
    });
    render(<CharacterEditor tab={tab} />);
    const pane = within(
      document.querySelector<HTMLElement>('[data-workbench-anchor="character.profile.world"]')!,
    );
    const read = () => {
      const current = parseCharacterData(
        useProjectStore.getState().admittedProject!.characters.iris!.data,
      )!.profiles.find((p) => p.id === 'world')!;
      if (current.kind !== 'model-3d') throw new Error('Expected Model profile');
      return current;
    };
    const flush = async () => {
      await act(async () => {
        projectEdits.endFieldSession('/characters/iris/data/profiles');
        await projectEdits.flushField('/characters/iris/data/profiles');
      });
    };
    const choose = async (label: string, value: string) => {
      await waitFor(() => expect(pane.getByLabelText(label)).toBeEnabled());
      fireEvent.change(pane.getByLabelText(label), { target: { value } });
    };
    const click = (name: string) => fireEvent.click(pane.getByRole('button', { name }));
    const initial = structuredClone(read());
    await pane.findByRole('option', { name: 'dance · Dance' });
    expect(
      within(pane.getByLabelText('Model Asset')).queryByRole('option', { name: 'dance' }),
    ).not.toBeInTheDocument();
    await choose('External VRMA clip', JSON.stringify({ assetId: 'dance', clip: 'Dance' }));
    await waitFor(() => expect(read().poses[0]?.clipAsset?.$ref.id).toBe('dance'));
    await flush();
    fireEvent.change(pane.getByLabelText('Mask name'), { target: { value: 'body' } });
    await waitFor(() =>
      expect(
        within(pane.getByLabelText('First mask node')).getByRole('option', { name: 'hips' }),
      ).toBeInTheDocument(),
    );
    await choose('First mask node', 'hips');
    await waitFor(() => expect(read().layerMasks).toEqual({ body: ['hips'] }));
    await flush();
    const user = userEvent.setup();
    fireEvent.click(pane.getByText('Gaze and inverse kinematics'));
    const gaze = within(pane.getByRole('group', { name: 'Authoritative gaze' }));
    await waitFor(() => expect(gaze.getByRole('combobox', { name: 'Target' })).toBeEnabled());
    await user.click(gaze.getByRole('combobox', { name: 'Target' }));
    await user.click(await screen.findByRole('option', { name: 'Active camera' }));
    await waitFor(() => expect(read().gaze).toEqual({ kind: 'activeCamera' }));
    await flush();
    await waitFor(() => expect(pane.getByRole('button', { name: 'Add chain' })).toBeEnabled());
    click('Add chain');
    const chain = within(pane.getByRole('group', { name: 'Chain 1' }));
    fireEvent.change(chain.getByLabelText('World point X'), { target: { value: '1' } });
    await waitFor(() =>
      expect(read().ik).toMatchObject([
        { binding: { limb: 'leftArm' }, target: { kind: 'worldPoint', position: [1, 0, 0] } },
      ]),
    );
    await flush();
    await choose('SpringBone world wind X', '2');
    await waitFor(() => expect(read().springWind).toEqual([2, 0, 0]));
    await flush();
    await waitFor(() =>
      expect(
        within(pane.getByLabelText('Blink target')).getByRole('option', { name: 'vrm' }),
      ).toBeInTheDocument(),
    );
    await choose('Blink target', 'vrm');
    await waitFor(() => expect(read().automaticAnimations.blink).toMatchObject({ vrm: true }));
    await flush();
    await waitFor(() =>
      expect(
        within(pane.getByLabelText('Speaking target')).getByRole('option', { name: 'vrm' }),
      ).toBeInTheDocument(),
    );
    await choose('Speaking target', 'vrm');
    await waitFor(() => expect(read().automaticAnimations.speaking).toMatchObject({ vrm: true }));
    await flush();
    const final = structuredClone(read());
    for (let i = 0; i < 7; i++)
      await act(async () => expect((await useCommandStore.getState().undoAsync()).ok).toBe(true));
    expect(read()).toEqual(initial);
    for (let i = 0; i < 7; i++)
      await act(async () => expect((await useCommandStore.getState().redoAsync()).ok).toBe(true));
    expect(read()).toEqual(final);
    const readCharacter = () =>
      parseCharacterData(useProjectStore.getState().admittedProject!.characters.iris!.data)!;
    const beforeMappings = structuredClone(readCharacter());
    const scope = (anchor: string) =>
      within(document.querySelector<HTMLElement>(`[data-workbench-anchor="${anchor}"]`)!);
    const selectExternal = async (anchor: string, collection: string) => {
      const fields = scope(anchor);
      await waitFor(() =>
        expect(
          within(fields.getByLabelText('External VRMA clip')).getByRole('option', {
            name: 'dance · Dance',
          }),
        ).toBeInTheDocument(),
      );
      fireEvent.change(fields.getByLabelText('External VRMA clip'), {
        target: { value: JSON.stringify({ assetId: 'dance', clip: 'Dance' }) },
      });
      await act(async () => {
        projectEdits.endFieldSession('/characters/iris/data/' + collection);
        await projectEdits.flushField('/characters/iris/data/' + collection);
      });
    };
    const expression = scope('character.expression.neutral');
    await waitFor(() =>
      expect(expression.getByRole('combobox', { name: 'Add VRM expression' })).toBeEnabled(),
    );
    await user.click(expression.getByRole('combobox', { name: 'Add VRM expression' }));
    await user.click(await screen.findByRole('option', { name: 'happy' }));
    await waitFor(() =>
      expect(readCharacter().expressions[0]?.profiles).toContainEqual(
        expect.objectContaining({ profileId: 'world', expressionWeights: { happy: 0 } }),
      ),
    );
    await act(async () => {
      projectEdits.endFieldSession('/characters/iris/data/expressions');
      await projectEdits.flushField('/characters/iris/data/expressions');
    });
    fireEvent.change(expression.getByLabelText('happy'), { target: { value: '0.8' } });
    fireEvent.blur(expression.getByLabelText('happy'));
    await act(async () => {
      projectEdits.endFieldSession('/characters/iris/data/expressions');
      await projectEdits.flushField('/characters/iris/data/expressions');
    });
    await selectExternal('character.expression.neutral', 'expressions');
    await selectExternal('character.gesture.wave', 'gestures');
    await selectExternal('character.idle.idle', 'idles');
    const mapping = {
      profileId: 'world',
      clip: 'Dance',
      clipAsset: { $ref: { collection: 'assets', id: 'dance' } },
    };
    expect(readCharacter().expressions[0]?.profiles).toContainEqual(
      expect.objectContaining({
        ...mapping,
        expressionWeights: { happy: 0.8 },
      }),
    );
    expect(readCharacter().gestures[0]?.profiles).toContainEqual(expect.objectContaining(mapping));
    expect(readCharacter().idles[0]?.profiles).toContainEqual(expect.objectContaining(mapping));
    const afterMappings = structuredClone(readCharacter());
    for (let i = 0; i < 5; i++)
      await act(async () => expect((await useCommandStore.getState().undoAsync()).ok).toBe(true));
    expect(readCharacter()).toEqual(beforeMappings);
    for (let i = 0; i < 5; i++)
      await act(async () => expect((await useCommandStore.getState().redoAsync()).ok).toBe(true));
    expect(readCharacter()).toEqual(afterMappings);
  }, 15_000);

  it('authors model-3d expressionSmoothing and preserves optional Expression fadeMs override', async () => {
    const project = createAuthoringProject();
    const data = defaultCharacterData('Iris');
    const profile = createCharacterProfile('world', 'World', 'model-3d', 'hero');
    if (profile.kind !== 'model-3d') throw new Error('Expected Model profile');
    project.characters.iris = {
      id: 'iris',
      label: 'Iris',
      data: {
        ...data,
        profiles: [...data.profiles, profile],
      },
    };
    project.assets.hero = {
      id: 'hero',
      label: 'hero',
      data: {
        kind: 'model',
        source: { type: 'project-file', path: 'assets/hero.vrm' },
        aliases: [],
        imageMetadata: null,
      },
    };
    admitNativeRendererCommandFixture(project);
    render(<CharacterEditor tab={tab} />);
    const pane = within(
      document.querySelector<HTMLElement>('[data-workbench-anchor="character.profile.world"]')!,
    );
    const readProfile = () => {
      const current = parseCharacterData(
        useProjectStore.getState().admittedProject!.characters.iris!.data,
      )!.profiles.find((p) => p.id === 'world')!;
      if (current.kind !== 'model-3d') throw new Error('Expected Model profile');
      return current;
    };
    const readExpression = () =>
      parseCharacterData(
        useProjectStore.getState().admittedProject!.characters.iris!.data,
      )!.expressions[0]!.profiles.find((p) => p.profileId === 'world') as
        | { fadeMs?: number }
        | undefined;
    const flush = async (path: string) => {
      await act(async () => {
        projectEdits.endFieldSession(path);
        await projectEdits.flushField(path);
      });
    };

    // Profile expressionSmoothing: default smooth-damp 120 ms -> custom 0 ms -> spring mode.
    const smoothTimeInput = pane.getByLabelText('Smooth time (ms)');
    fireEvent.change(smoothTimeInput, { target: { value: '0' } });
    fireEvent.blur(smoothTimeInput);
    await waitFor(() =>
      expect(readProfile().expressionSmoothing).toEqual({ mode: 'smooth-damp', smoothTimeMs: 0 }),
    );
    await flush('/characters/iris/data/profiles');

    fireEvent.change(pane.getByLabelText('Smoothing mode'), { target: { value: 'spring' } });
    await waitFor(() => expect(readProfile().expressionSmoothing).toEqual({ mode: 'spring' }));
    const stiffnessInput = pane.getByLabelText('Stiffness');
    fireEvent.change(stiffnessInput, { target: { value: '240' } });
    fireEvent.blur(stiffnessInput);
    await waitFor(() =>
      expect(readProfile().expressionSmoothing).toEqual({ mode: 'spring', stiffness: 240 }),
    );
    const dampingInput = pane.getByLabelText('Damping ratio');
    fireEvent.change(dampingInput, { target: { value: '0.6' } });
    fireEvent.blur(dampingInput);
    await waitFor(() =>
      expect(readProfile().expressionSmoothing).toEqual({
        mode: 'spring',
        stiffness: 240,
        dampingRatio: 0.6,
      }),
    );
    await flush('/characters/iris/data/profiles');

    // Expression optional fadeMs: omitted -> explicit 0 (instant cut) -> 250 -> clear back to inherit.
    const expression = within(
      document.querySelector<HTMLElement>(
        '[data-workbench-anchor="character.expression.neutral"]',
      )!,
    );
    const fadeInput = expression.getByLabelText('Fade override (ms)');
    expect((fadeInput as HTMLInputElement).value).toBe('');
    fireEvent.change(fadeInput, { target: { value: '0' } });
    await waitFor(() => expect(readExpression()?.fadeMs).toBe(0));
    await flush('/characters/iris/data/expressions');

    fireEvent.change(fadeInput, { target: { value: '250' } });
    await waitFor(() => expect(readExpression()?.fadeMs).toBe(250));
    await flush('/characters/iris/data/expressions');

    fireEvent.click(expression.getByRole('button', { name: 'Inherit profile' }));
    await waitFor(() => expect(readExpression()?.fadeMs).toBeUndefined());
    await flush('/characters/iris/data/expressions');
  }, 15_000);

  it('authors 15-viseme speaking, mouthMorphs, autoMouthMask, mouthPolicy, and warns on Expression over-drive', async () => {
    const project = createAuthoringProject();
    const data = defaultCharacterData('Iris');
    const profile = createCharacterProfile('world', 'World', 'model-3d', 'hero');
    if (profile.kind !== 'model-3d') throw new Error('Expected Model profile');
    project.characters.iris = {
      id: 'iris',
      label: 'Iris',
      data: {
        ...data,
        profiles: [...data.profiles, profile],
        expressions: [
          {
            id: 'neutral',
            label: 'Neutral',
            profiles: [
              ...data.expressions[0]!.profiles,
              {
                profileId: 'world',
                expressionWeights: { happy: 0.7, relaxed: 0.6 },
              },
            ],
          },
        ],
      },
    };
    project.assets.hero = {
      id: 'hero',
      label: 'hero',
      data: {
        kind: 'model',
        source: { type: 'project-file', path: 'assets/hero.vrm' },
        aliases: [],
        imageMetadata: null,
      },
    };
    const modelInspection = {
      ok: true,
      diagnostics: [],
      model: {
        sourceRevision: `sha256:${'a'.repeat(64)}`,
        defaultScene: 0,
        scenes: [{ name: 'Main', roots: [0] }],
        nodes: [
          {
            name: 'Head',
            children: [],
            mesh: 0,
            textureMaterials: [],
            camera: null,
            decomposable: true,
          },
        ],
        clips: [],
        cameras: [],
        materials: [],
        images: [],
        dependencies: [],
        bindings: [],
        meshes: [
          {
            morphTargets: [
              { name: 'vrc.v_aa', defaultWeight: 0, sparseDeltaCount: 1 },
              { name: 'vrc.v_pp', defaultWeight: 0, sparseDeltaCount: 1 },
              { name: 'Fcl_EYE_Close', defaultWeight: 0, sparseDeltaCount: 1 },
            ],
          },
        ],
        expressions: [
          {
            name: 'happy',
            isBinary: false,
            morphBindCount: 1,
            colorBindCount: 0,
            textureBindCount: 0,
          },
          {
            name: 'relaxed',
            isBinary: false,
            morphBindCount: 1,
            colorBindCount: 0,
            textureBindCount: 0,
          },
        ],
      },
    };
    Object.defineProperty(window.noveltea, 'nativeProjectInspectModelAsset', {
      configurable: true,
      value: vi.fn(async () => modelInspection),
    });
    admitNativeRendererCommandFixture(project);
    render(<CharacterEditor tab={tab} />);
    const pane = within(
      document.querySelector<HTMLElement>('[data-workbench-anchor="character.profile.world"]')!,
    );
    const readProfile = () => {
      const current = parseCharacterData(
        useProjectStore.getState().admittedProject!.characters.iris!.data,
      )!.profiles.find((p) => p.id === 'world')!;
      if (current.kind !== 'model-3d') throw new Error('Expected Model profile');
      return current;
    };
    const readExpression = () =>
      parseCharacterData(
        useProjectStore.getState().admittedProject!.characters.iris!.data,
      )!.expressions[0]!.profiles.find((p) => p.profileId === 'world') as
        | { mouthPolicy?: string }
        | undefined;
    const flush = async (path: string) => {
      await act(async () => {
        projectEdits.endFieldSession(path);
        await projectEdits.flushField(path);
      });
    };

    await pane.findByRole('button', { name: 'Auto-seed mouth morphs' });

    fireEvent.click(pane.getByLabelText('Auto-generate per-vertex mouth mask'));
    await waitFor(() => expect(readProfile().autoMouthMask).toBe(false));
    await flush('/characters/iris/data/profiles');

    fireEvent.click(pane.getByRole('button', { name: 'Auto-seed mouth morphs' }));
    await waitFor(() => expect(readProfile().mouthMorphs).toEqual(['vrc.v_aa', 'vrc.v_pp']));
    await flush('/characters/iris/data/profiles');

    fireEvent.change(pane.getByLabelText('Speaking target'), { target: { value: 'visemes' } });
    await waitFor(() =>
      expect(readProfile().automaticAnimations.speaking?.visemes).toEqual({
        aa: { morphWeights: { 'vrc.v_aa': 1 } },
        PP: { morphWeights: { 'vrc.v_pp': 1 } },
      }),
    );
    await flush('/characters/iris/data/profiles');

    fireEvent.click(pane.getByLabelText('Raw (disable viseme smoothing)'));
    await waitFor(() => expect(readProfile().automaticAnimations.speaking?.visemeSmoothMs).toBe(0));
    await flush('/characters/iris/data/profiles');

    const expression = within(
      document.querySelector<HTMLElement>(
        '[data-workbench-anchor="character.expression.neutral"]',
      )!,
    );
    expect(expression.getByTestId('expression-overdrive-warning')).toBeInTheDocument();
    fireEvent.change(expression.getByLabelText('Mouth policy'), { target: { value: 'blend' } });
    await waitFor(() => expect(readExpression()?.mouthPolicy).toBe('blend'));
    await flush('/characters/iris/data/expressions');
  }, 15_000);
});
