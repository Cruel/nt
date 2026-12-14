import { describe, expect, it } from 'vite-plus/test';
import {
  modelDrawableConflict,
  modelOccurrenceSelectors,
  modelSceneIndex,
  modelRootOwnershipTransform,
  resolveModelOccurrenceEditor,
  type ModelAttachment,
} from '@/editors/stages/model-occurrence-editing';
import type { ModelInspectionMetadata } from '../../shared/model-asset-inspection';
import type { ModelBinding } from '../../shared/project-schema/authoring-assets';

const sourceRevision = 'sha256:' + 'a'.repeat(64);
const model: ModelInspectionMetadata = {
  sourceRevision,
  defaultScene: null,
  scenes: [
    { name: 'main', roots: [0, 3] },
    { name: 'other', roots: [4] },
  ],
  nodes: [
    {
      name: 'body',
      children: [1, 2],
      decomposable: true,
      mesh: 0,
      textureMaterials: [],
      camera: null,
    },
    { name: 'door', children: [], decomposable: true, mesh: 0, textureMaterials: [], camera: null },
    {
      name: 'door',
      children: [],
      decomposable: false,
      mesh: 0,
      textureMaterials: [],
      camera: null,
    },
    {
      name: 'stand',
      children: [],
      decomposable: true,
      mesh: 0,
      textureMaterials: [],
      camera: null,
    },
    { name: 'body', children: [], decomposable: true, mesh: 0, textureMaterials: [], camera: null },
  ],
  clips: [
    {
      name: 'open',
      durationSeconds: 1,
      channels: [{ node: 1, path: 'rotation', interpolation: 'linear', keyCount: 2 }],
    },
    {
      name: 'close',
      durationSeconds: 1,
      channels: [{ node: 1, path: 'rotation', interpolation: 'linear', keyCount: 2 }],
    },
    {
      name: 'turn',
      durationSeconds: 1,
      channels: [{ node: 0, path: 'rotation', interpolation: 'linear', keyCount: 2 }],
    },
  ],
  materials: [],
  cameras: [],
  images: [],
  dependencies: [],
  bindings: [
    { bindingKey: 'left-door', resolvedIndex: 1, resolvedScene: 0 },
    { bindingKey: 'right-door', resolvedIndex: 2, resolvedScene: 0 },
  ],
};
const bindings: ModelBinding[] = [
  {
    kind: 'node',
    bindingKey: 'left-door',
    scene: { name: 'main' },
    path: [{ name: 'body' }, { name: 'door', occurrence: 0 }],
    sourceRevision,
  },
  {
    kind: 'node',
    bindingKey: 'right-door',
    scene: { name: 'main' },
    path: [{ name: 'body' }, { name: 'door', occurrence: 1 }],
    sourceRevision,
  },
];
const occurrence: ModelAttachment = {
  asset: { $ref: { collection: 'assets', id: 'cabinet' } },
  scene: 'main',
};

describe('Model occurrence authoring admission', () => {
  it('transfers rest TRS into and out of the Stage transform without applying it twice', () => {
    const metadata = structuredClone(model);
    metadata.nodes[0]!.localMatrix = [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 2, 3, 4, 1];
    const before = { ...occurrence, roots: ['body'], excludedClips: ['turn'] };
    const after = { ...before, rootTransformMode: 'stage-owned' as const };
    const node = {
      id: 'cabinet',
      model: before,
      transform: { position: [10, 20, 30] as [number, number, number] },
    };
    const promoted = modelRootOwnershipTransform(metadata, bindings, node, after);
    expect(promoted?.position).toEqual([12, 23, 34]);
    const restored = modelRootOwnershipTransform(
      metadata,
      bindings,
      { ...node, model: after, transform: promoted },
      before,
    );
    expect(restored?.position).toEqual(node.transform.position);
    expect(() =>
      modelRootOwnershipTransform(
        metadata,
        bindings,
        { ...node, model: after, transform: promoted },
        { ...before, roots: ['stand'] },
      ),
    ).toThrow(/before changing/);
  });
  it('rejects promotion that would introduce shear', () => {
    const metadata = structuredClone(model);
    const c = Math.SQRT1_2;
    metadata.nodes[0]!.localMatrix = [c, c, 0, 0, -c, c, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1];
    const before = { ...occurrence, roots: ['body'], excludedClips: ['turn'] };
    const after = { ...before, rootTransformMode: 'stage-owned' as const };
    expect(() =>
      modelRootOwnershipTransform(
        metadata,
        bindings,
        {
          id: 'cabinet',
          model: before,
          transform: { scale: [2, 1, 1] },
        },
        after,
      ),
    ).toThrow(/shear/i);
  });
  it('requires an unambiguous scene and binding for duplicate nodes', () => {
    expect(modelSceneIndex(model)).toBeNull();
    expect(modelSceneIndex(model, 'main')).toBe(0);
    expect(modelOccurrenceSelectors(model, bindings, 0).nodes.map((item) => item.key)).toEqual([
      'left-door',
      'right-door',
      'body',
      'stand',
    ]);
    expect(modelOccurrenceSelectors(model, bindings, 1).nodes.map((item) => item.key)).toEqual([
      'body',
    ]);
    expect(modelDrawableConflict({ id: 'cabinet', mesh: { primitive: 'box' } })).toBe(true);
    expect(modelDrawableConflict({ id: 'cabinet' })).toBe(false);
  });

  it('rejects overlapping roots and overrides outside the occurrence', () => {
    expect(() =>
      resolveModelOccurrenceEditor(model, bindings, {
        ...occurrence,
        roots: ['body', 'left-door'],
      }),
    ).toThrow(/overlap/i);
    expect(() =>
      resolveModelOccurrenceEditor(model, bindings, {
        ...occurrence,
        roots: ['stand'],
        nodeOverrides: { 'left-door': { position: [0, 0, 1] } },
      }),
    ).toThrow(/selector/i);
    expect(() =>
      resolveModelOccurrenceEditor(model, bindings, {
        ...occurrence,
        nodeOverrides: { 'right-door': { scale: [1, 1, 2] } },
      }),
    ).toThrow(/selector/i);
  });

  it('pins ambiguous scenes and restricts textures to the selected subtree', () => {
    const metadata = structuredClone(model);
    metadata.scenes[1]!.name = 'main';
    expect(modelSceneIndex(metadata, 'main')).toBeNull();
    expect(modelSceneIndex(metadata, undefined, { index: 1, sourceRevision })).toBe(1);
    expect(modelSceneIndex(metadata, undefined, { index: 1, sourceRevision: 'stale' })).toBeNull();
    metadata.materials = [
      { name: 'wood', alphaMode: 'OPAQUE', doubleSided: false, baseColorTexture: { image: 0 } },
      { name: 'metal', alphaMode: 'OPAQUE', doubleSided: false, baseColorTexture: { image: 1 } },
      { name: 'wood', alphaMode: 'OPAQUE', doubleSided: false, baseColorTexture: { image: 2 } },
    ];
    metadata.nodes[0]!.textureMaterials = [0];
    metadata.nodes[3]!.textureMaterials = [1];
    metadata.nodes[4]!.textureMaterials = [2];
    const placement = {
      ...occurrence,
      scene: undefined,
      sceneOrdinal: { index: 0, sourceRevision },
      roots: ['stand'],
    };
    expect(modelOccurrenceSelectors(metadata, bindings, 0).textures.map(({ key }) => key)).toEqual([
      'wood',
      'metal',
    ]);
    expect(
      resolveModelOccurrenceEditor(metadata, bindings, placement).textures.map(({ key }) => key),
    ).toEqual(['metal']);
    expect(() =>
      resolveModelOccurrenceEditor(metadata, bindings, {
        ...placement,
        textureOverrides: { wood: { baseColor: occurrence.asset } },
      }),
    ).toThrow(/selector/i);
  });

  it('locks a promoted root and excludes clips before admitting playback', () => {
    const promoted = { ...occurrence, roots: ['body'], rootTransformMode: 'stage-owned' as const };
    expect(() => resolveModelOccurrenceEditor(model, bindings, promoted)).toThrow(/non-excluded/i);
    const valid = { ...promoted, excludedClips: ['turn'] };
    const resolved = resolveModelOccurrenceEditor(model, bindings, valid);
    expect(resolved.writable.map((item) => item.key)).toEqual(['left-door']);
    expect(resolved.clips.map((item) => item.key)).toEqual(['open', 'close']);
    expect(() =>
      resolveModelOccurrenceEditor(model, bindings, { ...valid, clips: [{ clip: 'turn' }] }),
    ).toThrow();
    expect(() =>
      resolveModelOccurrenceEditor(model, bindings, {
        ...valid,
        clips: [{ clip: 'open' }, { clip: 'close' }],
      }),
    ).toThrow(/overlap/i);
    expect(() =>
      resolveModelOccurrenceEditor(model, bindings, {
        ...valid,
        nodeOverrides: { body: { position: [0, 1, 0] } },
      }),
    ).toThrow();
  });

  it('admits native layered clip arbitration and rejects duplicate layer writers or masks', () => {
    const validate = (clips: NonNullable<ModelAttachment['clips']>) =>
      resolveModelOccurrenceEditor(model, bindings, { ...occurrence, clips });
    expect(() =>
      validate([
        { clip: 'open' },
        { clip: 'open', layer: 1, mode: 'additive', mask: ['left-door'] },
        { clip: 'close', layer: 2, weight: 0.5 },
      ]),
    ).not.toThrow();
    expect(() =>
      validate([
        { clip: 'open', layer: 1 },
        { clip: 'turn', layer: 1 },
      ]),
    ).toThrow(/layer/i);
    expect(() => validate([{ clip: 'open' }, { clip: 'close' }])).toThrow(/overlap/i);
    expect(() => validate([{ clip: 'open', layer: 1, mask: ['right-door'] }])).toThrow(/selector/i);
    expect(() => validate([{ clip: 'open', layer: 1, mask: ['left-door', 'left-door'] }])).toThrow(
      /same target/i,
    );
  });
});
