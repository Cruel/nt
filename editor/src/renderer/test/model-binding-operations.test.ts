import { describe, expect, it } from 'vite-plus/test';
import {
  createInitialCommandBusState,
  executeCommand,
  redoCommand,
  undoCommand,
} from './command-test-utils';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { parseAssetData, type ModelBinding } from '../../shared/project-schema/authoring-assets';
import { modelAssetInspectionSchema } from '../../shared/model-asset-inspection';
import {
  bindingForTarget,
  modelBindingPatch,
  modelBindingTargets,
} from '@/project/model-binding-operations';
import { toJsonValue } from '@/project/json-value';

const oldRevision = `sha256:${'a'.repeat(64)}`;
const newRevision = `sha256:${'b'.repeat(64)}`;
const oldBinding: ModelBinding = {
  kind: 'node',
  bindingKey: 'door',
  scene: { name: 'Main' },
  path: [{ name: 'Door', occurrence: 0 }],
  sourceRevision: oldRevision,
};

const model = modelAssetInspectionSchema.parse({
  ok: false,
  diagnostics: [
    {
      code: 'model.binding_stale',
      severity: 'error',
      message: 'Review required',
      path: '/assets/cabinet/data/modelBindings/0',
    },
  ],
  model: {
    sourceRevision: newRevision,
    defaultScene: null,
    scenes: [
      { name: 'Main', roots: [0, 1] },
      { name: 'Other', roots: [2] },
    ],
    nodes: [
      {
        name: 'Door',
        children: [3],
        mesh: 0,
        textureMaterials: [],
        camera: null,
        decomposable: true,
      },
      {
        name: 'Door',
        children: [],
        mesh: 0,
        textureMaterials: [],
        camera: null,
        decomposable: true,
      },
      { name: '', children: [], mesh: 0, textureMaterials: [], camera: null, decomposable: true },
      {
        name: 'Handle',
        children: [],
        mesh: 0,
        textureMaterials: [],
        camera: null,
        decomposable: true,
      },
    ],
    clips: [
      {
        name: 'Open',
        durationSeconds: 1,
        channels: [{ node: 0, path: 'rotation', interpolation: 'linear', keyCount: 2 }],
      },
    ],
    cameras: [],
    materials: [
      { name: 'Wood', alphaMode: 'opaque', doubleSided: false },
      { name: 'Wood', alphaMode: 'opaque', doubleSided: false, baseColorTexture: { image: 0 } },
    ],
    images: [
      { name: 'Grain', mimeType: 'image/png', hasAlpha: false, dependency: null, byteSize: 100 },
    ],
    dependencies: [],
    bindings: [{ bindingKey: 'door' }],
  },
}).model!;

function project() {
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
  project.assets.grain = {
    id: 'grain',
    label: 'Grain',
    data: {
      kind: 'image',
      source: { type: 'project-file', path: 'assets/images/grain.png' },
      aliases: [],
      imageMetadata: { width: 1, height: 1, hasAlpha: false, orientation: 1 },
    },
  };
  return project;
}

describe('Model Binding authoring', () => {
  it('uses sibling-scoped selectors and pins duplicates and unnamed targets only', () => {
    const targets = modelBindingTargets(model);
    expect(
      bindingForTarget(
        targets.find((target) => target.id === 'node:0:0:3')!,
        'handle',
        newRevision,
      ),
    ).toEqual({
      kind: 'node',
      bindingKey: 'handle',
      scene: { name: 'Main' },
      path: [{ name: 'Door', occurrence: 0 }, { name: 'Handle' }],
      sourceRevision: newRevision,
    });
    expect(
      bindingForTarget(targets.find((target) => target.id === 'node:1:2')!, 'other', newRevision),
    ).toMatchObject({ path: [{ name: '', occurrence: 0 }], sourceRevision: newRevision });
    expect(
      bindingForTarget(targets.find((target) => target.id === 'clip:0')!, 'open', newRevision),
    ).toEqual({ kind: 'clip', bindingKey: 'open', clip: { name: 'Open' } });
    expect(targets.some((target) => target.id === 'material:0')).toBe(true);
    expect(
      bindingForTarget(
        targets.find((target) => target.id === 'material:1')!,
        'wood',
        newRevision,
        'grain',
      ),
    ).toEqual({
      kind: 'material',
      bindingKey: 'wood',
      sourceMaterial: { name: 'Wood', occurrence: 1 },
      sourceRevision: newRevision,
      textureOverrides: { baseColor: { $ref: { collection: 'assets', id: 'grain' } } },
    });
  });

  it('repairs, confirms, binds an Image and deletes via independently undoable commands', () => {
    const initial = createInitialCommandBusState(toJsonValue(project()));
    const getBindings = (document: unknown) =>
      parseAssetData((document as ReturnType<typeof project>).assets.cabinet!.data)!.modelBindings;
    const targets = modelBindingTargets(model);
    const remapped = bindingForTarget(
      targets.find((target) => target.id === 'node:0:1')!,
      'door',
      newRevision,
    );
    const data = parseAssetData(project().assets.cabinet!.data)!;
    const repair = executeCommand(initial, {
      type: 'project.applyPatch',
      payload: modelBindingPatch('cabinet', data, 'door', remapped),
    });
    expect(repair.ok).toBe(true);
    expect(getBindings(repair.state.document)).toEqual([remapped]);
    const undone = undoCommand(repair.state);
    expect(undone.ok).toBe(true);
    expect(getBindings(undone.state.document)).toEqual([oldBinding]);
    const redone = redoCommand(undone.state);
    expect(redone.ok).toBe(true);
    expect(getBindings(redone.state.document)).toEqual([remapped]);
    const texture = bindingForTarget(
      targets.find((target) => target.id === 'material:1')!,
      'wood',
      newRevision,
      'grain',
    );
    const bind = executeCommand(redone.state, {
      type: 'project.applyPatch',
      payload: modelBindingPatch(
        'cabinet',
        { ...data, modelBindings: [remapped] },
        'wood',
        texture,
      ),
    });
    expect(bind.ok).toBe(true);
    expect(getBindings(bind.state.document)).toEqual([remapped, texture]);
    expect(getBindings(undoCommand(bind.state).state.document)).toEqual([remapped]);
    const remove = executeCommand(bind.state, {
      type: 'project.applyPatch',
      payload: modelBindingPatch(
        'cabinet',
        { ...data, modelBindings: [remapped, texture] },
        'door',
        null,
      ),
    });
    expect(remove.ok).toBe(true);
    expect(getBindings(remove.state.document)).toEqual([texture]);
    expect(getBindings(undoCommand(remove.state).state.document)).toEqual([remapped, texture]);
  });

  it('extracts an Image Asset and binds it in one undoable command', () => {
    const initial = createInitialCommandBusState(toJsonValue(project()));
    const target = modelBindingTargets(model).find((item) => item.id === 'material:1')!;
    const binding = bindingForTarget(target, 'wood', newRevision);
    const extracted = executeCommand(initial, {
      type: 'asset.extractModelTexture',
      payload: {
        modelAssetId: 'cabinet',
        binding,
        fileOrigin: 'copied-by-import',
        asset: {
          kind: 'image',
          originalName: 'cabinet-texture.png',
          originalPath: '/tmp/cabinet.glb',
          projectRelativePath: 'assets/images/cabinet-texture.png',
          extension: '.png',
          mimeType: 'image/png',
          byteSize: 100,
          contentHash: newRevision,
          importedAt: '2026-12-12T00:00:00.000Z',
          imageMetadata: { width: 1, height: 1, hasAlpha: false, orientation: 1 },
        },
      },
    });
    expect(extracted.ok).toBe(true);
    const updated = extracted.state.document as ReturnType<typeof project>;
    expect(updated.assets['cabinet-texture']).toBeDefined();
    expect(parseAssetData(updated.assets.cabinet!.data)!.modelBindings).toEqual([
      oldBinding,
      {
        ...binding,
        textureOverrides: { baseColor: { $ref: { collection: 'assets', id: 'cabinet-texture' } } },
      },
    ]);
    const undone = undoCommand(extracted.state);
    expect(undone.ok).toBe(true);
    expect(undone.state.document).toEqual(initial.document);
    expect(redoCommand(undone.state).state.document).toEqual(extracted.state.document);
  });
});
