import { beforeEach, describe, expect, it, vi } from 'vite-plus/test';
import { act, fireEvent, render, screen, waitFor, within } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { ModelAssetInspector } from '@/editors/assets/ModelAssetInspector';
import { useCommandStore } from '@/commands/command-store';
import { useProjectStore } from '@/project/project-store';
import { admitNativeRendererCommandFixture } from '../test-support/native-acknowledged-command-fixture';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { parseAssetData, type ModelBinding } from '../../shared/project-schema/authoring-assets';
import { isAuthoringProjectView } from '../../shared/project-schema/authoring-project-view';
import type { ModelAssetInspection } from '../../shared/model-asset-inspection';
import type { ImportedAssetMetadata } from '../../shared/asset-import';
import type { ModelPreviewInputs } from '../../shared/focused-preview-contracts';

// The native WebGL2 witness independently checks the real host; this fixture
// observes the renderer's requested scene and its CommandBus boundary.
vi.mock('@/preview/DerivedPreviewPane', () => ({
  DerivedPreviewPane: ({ inputs }: { inputs: ModelPreviewInputs }) => (
    <>
      <output data-testid="model-preview-scene">{inputs.sceneIndex}</output>
      <output data-testid="model-preview-clip">{inputs.clipIndex ?? 'none'}</output>
      <output data-testid="model-preview-inputs">{JSON.stringify(inputs)}</output>
    </>
  ),
}));

const oldRevision = `sha256:${'a'.repeat(64)}`;
const sourceRevision = `sha256:${'b'.repeat(64)}`;
const oldBinding: ModelBinding = {
  kind: 'node',
  bindingKey: 'door',
  scene: { name: 'Main' },
  path: [{ name: 'Door', occurrence: 0 }],
  sourceRevision: oldRevision,
};
const metadata: NonNullable<ModelAssetInspection['model']> = {
  sourceRevision,
  defaultScene: null,
  scenes: [
    { name: 'Main', roots: [0, 1] },
    { name: 'Other', roots: [2] },
  ],
  nodes: ['Door', 'Door', 'Window'].map((name) => ({
    name,
    children: [],
    mesh: 0,
    textureMaterials: [0],
    camera: null,
    decomposable: true,
  })),
  clips: [
    {
      name: 'Open',
      durationSeconds: 1,
      channels: [{ node: 0, path: 'rotation', interpolation: 'linear', keyCount: 2 }],
    },
  ],
  materials: [
    { name: 'Wood', alphaMode: 'opaque', doubleSided: false, baseColorTexture: { image: 0 } },
  ],
  images: [
    { name: 'Grain', mimeType: 'image/png', dependency: null, hasAlpha: false, byteSize: 100 },
  ],
  cameras: [],
  dependencies: [{ path: 'assets/models/source.bin', contentHash: sourceRevision, byteSize: 36 }],
  bindings: [],
};

function InspectorFixture() {
  const document = useProjectStore((state) => state.document);
  const data = isAuthoringProjectView(document)
    ? parseAssetData(document.assets.cabinet?.data)
    : null;
  return (
    data && (
      <ModelAssetInspector
        assetId="cabinet"
        data={data}
        ownerTabId="cabinet"
        graphRevision={null}
      />
    )
  );
}

beforeEach(() => {
  useCommandStore.getState().resetCommandHistory();
  useProjectStore.getState().clearProject();
});

describe('Model Asset Inspector', () => {
  it('displays native humanoid metadata and auditions expressions, VRMA and springs without commands', async () => {
    const project = createAuthoringProject();
    for (const [id, path] of [
      ['cabinet', 'avatar.vrm'],
      ['dance', 'dance.vrma'],
      ['ordinary', 'ordinary.glb'],
    ] as const) {
      project.assets[id] = {
        id,
        label: id,
        data: {
          kind: 'model',
          source: { type: 'project-file', path: 'assets/models/' + path },
          aliases: [],
          imageMetadata: null,
        },
      };
    }
    const fixture = admitNativeRendererCommandFixture(project);
    const avatar = {
      ...metadata,
      humanoid: { bones: { hips: 0 }, restHipsHeight: 1 },
      meta: {
        name: 'Avatar',
        version: '1',
        authors: ['Artist'],
        licenseUrl: 'https://example.com/license',
        allowRedistribution: false,
        thumbnailImage: 0,
        thumbnailDataUrl:
          'data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGP4z8DwHwAFAAH/iZk9HQAAAABJRU5ErkJggg==',
      },
      expressions: [
        {
          name: 'happy',
          isBinary: false,
          morphBindCount: 1,
          colorBindCount: 0,
          textureBindCount: 0,
        },
        {
          name: 'vrc.v_aa',
          isBinary: false,
          morphBindCount: 1,
          colorBindCount: 0,
          textureBindCount: 0,
        },
        {
          name: 'vrc.v_pp',
          isBinary: false,
          morphBindCount: 1,
          colorBindCount: 0,
          textureBindCount: 0,
        },
      ],
      springBones: {
        springCount: 1,
        jointCount: 1,
        colliderCount: 0,
        colliderGroupCount: 0,
        interactionCount: 0,
      },
    };
    Object.defineProperty(window.noveltea, 'nativeProjectInspectModelAsset', {
      configurable: true,
      value: vi.fn(async (_session: string, _revision: number, id: string) => ({
        ok: true,
        diagnostics: [],
        model:
          id === 'cabinet'
            ? avatar
            : id === 'dance'
              ? {
                  ...metadata,
                  animationOnly: true,
                  vrmaClips: [
                    { name: 'Dance', durationSeconds: 2, hasBoneTracks: true, expressions: [] },
                  ],
                }
              : metadata,
      })),
    });
    render(<InspectorFixture />);
    await screen.findByText('Humanoid Rig (1/55 bones)');
    expect(screen.getByText('Detected viseme rig: VRChat (2/15)')).toBeInTheDocument();
    expect(screen.getByText('head · Required · Unmapped')).toBeInTheDocument();
    expect(screen.getByText('leftEye · Optional · Unmapped')).toBeInTheDocument();
    expect(screen.getByText('Artist')).toBeInTheDocument();
    expect(screen.getByAltText('VRM avatar thumbnail')).toHaveAttribute(
      'src',
      avatar.meta.thumbnailDataUrl,
    );
    expect(screen.getByText('allowRedistribution').nextElementSibling).toHaveTextContent('No');
    fireEvent.click(screen.getByText('Audition controls'));
    const read = () => JSON.parse(screen.getByTestId('model-preview-inputs').textContent!);
    await screen.findByRole('option', { name: 'dance · Dance' });
    fireEvent.change(screen.getByLabelText('Expression: happy'), { target: { value: '0.7' } });
    fireEvent.change(screen.getByLabelText('SpringBone preview'), { target: { value: 'live' } });
    fireEvent.change(screen.getByLabelText('External VRMA clip'), {
      target: { value: JSON.stringify({ assetId: 'dance', clip: 'Dance' }) },
    });
    expect(read()).toMatchObject({
      expressionWeights: { happy: 0.7 },
      springBonePreview: 'live',
      externalVrma: { assetId: 'dance', clip: 'Dance' },
      clipIndex: null,
    });
    fireEvent.change(screen.getByLabelText('Add initial clip'), { target: { value: 'Open' } });
    expect(read()).not.toHaveProperty('externalVrma');
    expect(read().layers).toMatchObject([{ clip: 'Open', layer: 0 }]);
    fireEvent.click(screen.getByRole('button', { name: 'Reset audition' }));
    expect(read()).not.toHaveProperty('expressionWeights');
    expect(read()).not.toHaveProperty('springBonePreview');
    expect(fixture.patch).not.toHaveBeenCalled();
    expect(fixture.save).not.toHaveBeenCalled();
  });
  it('auditions native morph, visibility and layered crossfade inputs without editing the Asset', async () => {
    const project = createAuthoringProject();
    project.assets.cabinet = {
      id: 'cabinet',
      label: 'Cabinet',
      data: {
        kind: 'model',
        source: { type: 'project-file', path: 'assets/models/cabinet.glb' },
        aliases: [],
        imageMetadata: null,
        modelBindings: [{ kind: 'morph', bindingKey: 'smile', target: { name: 'Smile' } }],
      },
    };
    const fixture = admitNativeRendererCommandFixture(project);
    const model = {
      ...metadata,
      nodes: metadata.nodes.map((node, i) => ({ ...node, name: 'Node' + i })),
      meshes: [{ morphTargets: [{ name: 'Smile', defaultWeight: 0.2, sparseDeltaCount: 12 }] }],
      skins: [
        {
          name: 'Body',
          joints: [
            { node: 0, inverseBindMatrix: [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1] },
          ],
        },
      ],
      clips: [
        ...metadata.clips,
        {
          name: 'Smile',
          durationSeconds: 1,
          channels: [],
          morphChannels: [{ node: 0, target: 0, interpolation: 'linear', keyCount: 2 }],
        },
      ],
      bindings: [{ bindingKey: 'smile', resolvedMorphTargets: [{ node: 0, target: 0 }] }],
    };
    Object.defineProperty(window.noveltea, 'nativeProjectInspectModelAsset', {
      configurable: true,
      value: vi.fn(async () => ({ ok: true, diagnostics: [], model })),
    });
    render(<InspectorFixture />);
    const read = () => JSON.parse(screen.getByTestId('model-preview-inputs').textContent!);
    await screen.findByText('Audition controls');
    expect(screen.getByText('Skins (1)')).toBeInTheDocument();
    const user = userEvent.setup();
    const chooseCombo = async (label: string, option: string) => {
      await user.click(screen.getByRole('combobox', { name: label }));
      await user.click(await screen.findByRole('option', { name: option }));
    };
    await chooseCombo('Add morph', 'smile · Smile');
    fireEvent.change(screen.getByLabelText('smile'), { target: { value: '0.8' } });
    await chooseCombo('Add visibility override', 'Node0');
    fireEvent.change(screen.getByLabelText('Add initial clip'), { target: { value: 'Open' } });
    fireEvent.change(screen.getByLabelText('Add initial clip'), { target: { value: 'Smile' } });
    const layer = within(screen.getByRole('group', { name: 'Smile' }));
    fireEvent.change(layer.getByLabelText('Fade (ms)'), { target: { value: '250' } });
    fireEvent.blur(layer.getByLabelText('Fade (ms)'));
    expect(read()).toMatchObject({
      morphWeights: { smile: 0.8 },
      nodeVisibility: { Node0: false },
      layers: [
        { clip: 'Open', layer: 0 },
        { clip: 'Smile', layer: 1, fadeMs: 250 },
      ],
    });
    fireEvent.click(screen.getByRole('button', { name: 'Reset audition' }));
    expect(read()).not.toHaveProperty('layers');
    expect(read()).not.toHaveProperty('morphWeights');
    expect(read()).not.toHaveProperty('nodeVisibility');
    expect(fixture.patch).not.toHaveBeenCalled();
    expect(fixture.save).not.toHaveBeenCalled();
  });
  it('discards an extracted texture when the working revision changes before publication', async () => {
    const project = createAuthoringProject();
    project.assets.cabinet = {
      id: 'cabinet',
      label: 'Cabinet',
      data: {
        kind: 'model',
        source: { type: 'project-file', path: 'assets/models/cabinet.glb' },
        aliases: [],
        imageMetadata: null,
      },
    };
    const fixture = admitNativeRendererCommandFixture(project);
    const session = useProjectStore.getState().projectSessionId!;
    const revision = useCommandStore.getState().nativeWorkingRevision!;
    const inspection = vi.fn<typeof window.noveltea.nativeProjectInspectModelAsset>(async () => ({
      ok: true,
      diagnostics: [],
      model: metadata,
    }));
    const extracted: ImportedAssetMetadata = {
      originalPath: 'assets/models/cabinet.glb',
      originalName: 'grain.png',
      projectRelativePath: 'assets/images/grain.png',
      kind: 'image' as const,
      extension: '.png',
      mimeType: 'image/png',
      byteSize: 100,
      contentHash: sourceRevision,
      importedAt: '2026-07-19T00:00:00.000Z',
      imageMetadata: { width: 1, height: 1, hasAlpha: false, orientation: 1 },
    };
    const extract = vi.fn<typeof window.noveltea.nativeProjectExtractModelTexture>(async () => {
      useCommandStore.setState({ nativeWorkingRevision: revision + 1 });
      return extracted;
    });
    const discard = vi.fn<typeof window.noveltea.nativeProjectDiscardModelTexture>(async () => {});
    for (const [name, value] of [
      ['nativeProjectInspectModelAsset', inspection],
      ['nativeProjectExtractModelTexture', extract],
      ['nativeProjectDiscardModelTexture', discard],
    ] as const)
      Object.defineProperty(window.noveltea, name, { configurable: true, value });
    render(<InspectorFixture />);
    const user = userEvent.setup();
    await user.click(await screen.findByRole('button', { name: 'Extract to Image Asset' }));
    await waitFor(() =>
      expect(discard).toHaveBeenCalledExactlyOnceWith(session, extracted.projectRelativePath),
    );
    expect(extract).toHaveBeenCalledExactlyOnceWith(session, revision, {
      assetId: 'cabinet',
      material: 0,
      sourceRevision,
    });
    expect(fixture.patch).not.toHaveBeenCalled();
    expect(fixture.save).not.toHaveBeenCalled();
  });

  it('edits the existing Image binding when multiple public keys address one texture slot', async () => {
    const project = createAuthoringProject();
    const alias: ModelBinding = {
      kind: 'material',
      bindingKey: 'wood-alias',
      sourceMaterial: { name: 'Wood' },
    };
    const imageBinding: ModelBinding = {
      kind: 'material',
      bindingKey: 'wood-image',
      sourceMaterial: { name: 'Wood' },
      textureOverrides: { baseColor: { $ref: { collection: 'assets', id: 'grain' } } },
    };
    project.assets.cabinet = {
      id: 'cabinet',
      label: 'Cabinet',
      data: {
        kind: 'model',
        source: { type: 'project-file', path: 'assets/models/cabinet.glb' },
        aliases: [],
        imageMetadata: null,
        modelBindings: [alias, imageBinding],
      },
    };
    for (const id of ['grain', 'paint']) {
      project.assets[id] = {
        id,
        label: id === 'grain' ? 'Grain Image' : 'Paint Image',
        data: {
          kind: 'image',
          source: { type: 'project-file', path: `assets/images/${id}.png` },
          aliases: [],
          imageMetadata: { width: 1, height: 1, hasAlpha: false, orientation: 1 },
        },
      };
    }
    const fixture = admitNativeRendererCommandFixture(project);
    const inspection = vi.fn<typeof window.noveltea.nativeProjectInspectModelAsset>(async () => ({
      ok: true,
      diagnostics: [],
      model: {
        ...metadata,
        bindings: [
          { bindingKey: 'wood-alias', resolvedIndex: 0 },
          { bindingKey: 'wood-image', resolvedIndex: 0 },
        ],
      },
    }));
    Object.defineProperty(window.noveltea, 'nativeProjectInspectModelAsset', {
      configurable: true,
      value: inspection,
    });
    render(<InspectorFixture />);
    const user = userEvent.setup();
    expect(await screen.findByText('Image Asset: Grain Image')).toBeInTheDocument();
    await user.click(screen.getByRole('button', { name: 'Bind image' }));
    expect(screen.getByDisplayValue('wood-image')).toBeDisabled();
    await user.click(screen.getByRole('combobox', { name: 'Image Asset' }));
    await user.click(
      within(await screen.findByRole('listbox')).getByRole('option', { name: 'Paint Image' }),
    );
    await user.selectOptions(screen.getByLabelText('Normal'), 'grain');
    await user.click(screen.getByRole('button', { name: 'Apply / confirm' }));
    await waitFor(() => expect(fixture.patch).toHaveBeenCalledTimes(1));
    await waitFor(() =>
      expect(useProjectStore.getState().document).toMatchObject({
        assets: {
          cabinet: {
            data: {
              modelBindings: [
                alias,
                {
                  ...imageBinding,
                  textureOverrides: {
                    baseColor: { $ref: { collection: 'assets', id: 'paint' } },
                    normal: { $ref: { collection: 'assets', id: 'grain' } },
                  },
                },
              ],
            },
          },
        },
      }),
    );
    expect(await screen.findByText('Image Asset: Paint Image')).toBeInTheDocument();
    await act(async () => {
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
    });
    expect(await screen.findByText('Image Asset: Grain Image')).toBeInTheDocument();
    await act(async () => {
      expect((await useCommandStore.getState().redoAsync()).ok).toBe(true);
    });
    expect(await screen.findByText('Image Asset: Paint Image')).toBeInTheDocument();
  });

  it('switches scenes without a command and explicitly reconfirms an ordinal without changing its public key', async () => {
    const project = createAuthoringProject();
    project.assets.cabinet = {
      id: 'cabinet',
      label: 'Cabinet',
      data: {
        kind: 'model',
        source: { type: 'project-file', path: 'assets/models/cabinet.glb' },
        aliases: [],
        imageMetadata: null,
        modelBindings: [oldBinding],
      },
    };
    const fixture = admitNativeRendererCommandFixture(project);
    const inspection = vi.fn<typeof window.noveltea.nativeProjectInspectModelAsset>(async () => {
      const document = useProjectStore.getState().document;
      const data = isAuthoringProjectView(document)
        ? parseAssetData(document.assets.cabinet?.data)
        : null;
      const stale = data?.modelBindings?.[0]?.sourceRevision !== sourceRevision;
      return {
        ok: !stale,
        diagnostics: stale
          ? [
              {
                code: 'model.binding_stale',
                severity: 'error',
                path: '/assets/cabinet/data/modelBindings/0',
                message: 'Source revision requires review.',
              },
            ]
          : [],
        model: {
          ...metadata,
          bindings: [
            { bindingKey: 'door', ...(stale ? {} : { resolvedIndex: 0, resolvedScene: 0 }) },
          ],
        },
      };
    });
    Object.defineProperty(window.noveltea, 'nativeProjectInspectModelAsset', {
      configurable: true,
      value: inspection,
    });
    render(<InspectorFixture />);
    const user = userEvent.setup();
    expect(await screen.findByTestId('model-preview-scene')).toHaveTextContent('0');
    const hierarchy = within(screen.getByText('Node hierarchy').closest('details')!);
    expect(hierarchy.getByText('Main / Door [1]')).toBeInTheDocument();
    expect(hierarchy.getByText('Main / Door [2]')).toBeInTheDocument();
    expect(screen.getByText('Open · 1 s')).toBeInTheDocument();
    await user.click(screen.getByText('Open · 1 s').closest('details')!.querySelector('summary')!);
    await user.click(screen.getByRole('button', { name: 'Audition clip' }));
    expect(screen.getByTestId('model-preview-clip')).toHaveTextContent('0');
    expect(fixture.patch).not.toHaveBeenCalled();
    expect(screen.getByText('Wood · opaque')).toBeInTheDocument();
    expect(screen.getByText('assets/models/source.bin')).toBeInTheDocument();
    await user.click(screen.getByRole('combobox'));
    await user.click(await screen.findByRole('option', { name: 'Other [2]' }));
    expect(screen.getByTestId('model-preview-scene')).toHaveTextContent('1');
    expect(screen.getByTestId('model-preview-clip')).toHaveTextContent('none');
    expect(screen.getByText('Other / Window')).toBeInTheDocument();
    expect(hierarchy.queryByText('Main / Door [1]')).not.toBeInTheDocument();
    expect(fixture.patch).not.toHaveBeenCalled();
    await user.click(screen.getByRole('button', { name: 'Edit / repair' }));
    const apply = screen.getByRole('button', { name: 'Apply / confirm' });
    expect(apply).toBeDisabled();
    expect(screen.getByDisplayValue('door')).toBeDisabled();
    await user.click(screen.getAllByRole('combobox')[1]!);
    await user.click(await screen.findByRole('option', { name: 'node · Main / Door [1]' }));
    await user.click(apply);
    await waitFor(() => expect(fixture.patch).toHaveBeenCalledTimes(1));
    await waitFor(() =>
      expect(useProjectStore.getState().document).toMatchObject({
        assets: { cabinet: { data: { modelBindings: [{ ...oldBinding, sourceRevision }] } } },
      }),
    );
    expect(await screen.findByTestId('model-preview-scene')).toHaveTextContent('1');
    await act(async () => {
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
    });
    expect(useProjectStore.getState().document).toMatchObject({
      assets: { cabinet: { data: { modelBindings: [oldBinding] } } },
    });
    await act(async () => {
      expect((await useCommandStore.getState().redoAsync()).ok).toBe(true);
    });
    expect(useProjectStore.getState().document).toMatchObject({
      assets: { cabinet: { data: { modelBindings: [{ ...oldBinding, sourceRevision }] } } },
    });
  });
});
