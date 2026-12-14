import type {
  ModelInspectionMetadata,
  ModelStageImportPlan,
} from '../../shared/model-asset-inspection';
import type { AuthoringProject } from '../../shared/project-schema/authoring-project';
import {
  parseAssetData,
  type AssetData,
  type ModelBinding,
} from '../../shared/project-schema/authoring-assets';
import { buildJsonPointer } from './json-pointer';
import type { JsonPatchOperation } from './json-patch';
import { jsonValuesEqual, toJsonValue } from './json-value';

type Selector = { name: string; occurrence?: number };
type Target =
  | { kind: 'node'; scene: Selector; path: Selector[] }
  | { kind: 'clip'; clip: Selector }
  | { kind: 'material'; sourceMaterial: Selector }
  | { kind: 'morph'; target: Extract<ModelBinding, { kind: 'morph' }>['target'] };

export interface ModelBindingTarget {
  id: string;
  label: string;
  target: Target;
}

function selector<T extends { name: string }>(items: readonly T[], index: number): Selector {
  const name = items[index]!.name;
  const matching = items.filter((item) => item.name === name);
  return matching.length === 1 && name
    ? { name }
    : { name, occurrence: items.slice(0, index).filter((item) => item.name === name).length };
}

function selectorLabel(value: Selector): string {
  return `${value.name || '—'}${value.occurrence === undefined ? '' : ` [${value.occurrence + 1}]`}`;
}

export function modelBindingTargets(model: ModelInspectionMetadata): ModelBindingTarget[] {
  const targets: ModelBindingTarget[] = [];
  for (const [sceneIndex, scene] of model.scenes.entries()) {
    const sceneSelector = selector(model.scenes, sceneIndex);
    function visit(siblings: number[], path: Selector[], ancestors: number[]) {
      if (path.length >= 64) return;
      const nodes = siblings.map((index) => model.nodes[index]!);
      for (const [position, nodeIndex] of siblings.entries()) {
        const node = nodes[position];
        if (!node || ancestors.includes(nodeIndex)) continue;
        const next = [...path, selector(nodes, position)];
        targets.push({
          id: `node:${sceneIndex}:${[...ancestors, nodeIndex].join(':')}`,
          label: [sceneSelector, ...next].map(selectorLabel).join(' / '),
          target: { kind: 'node', scene: sceneSelector, path: next },
        });
        visit(node.children, next, [...ancestors, nodeIndex]);
      }
    }
    visit(scene.roots, [], []);
  }
  for (const [index] of model.clips.entries()) {
    const clip = selector(model.clips, index);
    targets.push({
      id: `clip:${index}`,
      label: selectorLabel(clip),
      target: { kind: 'clip', clip },
    });
  }
  for (const [index] of model.materials.entries()) {
    const selected = selector(model.materials, index);
    targets.push({
      id: `material:${index}`,
      label: selectorLabel(selected),
      target: { kind: 'material', sourceMaterial: selected },
    });
  }
  const named = new Set<string>();
  const ambiguous = new Set<string>();
  for (const [mesh, info] of (model.meshes ?? []).entries()) {
    const localNames = new Set<string>();
    for (const [ordinal, morph] of info.morphTargets.entries()) {
      if (morph.name) {
        if (localNames.has(morph.name)) ambiguous.add(morph.name);
        named.add(morph.name);
        localNames.add(morph.name);
      }
      targets.push({
        id: `morph:${mesh}:${ordinal}`,
        label: `${morph.name || '—'} · Mesh ${mesh + 1} / ${ordinal + 1}`,
        target: { kind: 'morph', target: { mesh, ordinal } },
      });
    }
  }
  for (const name of named) {
    if (!ambiguous.has(name))
      targets.push({
        id: `morph:name:${name}`,
        label: name,
        target: { kind: 'morph', target: { name } },
      });
  }
  for (const [node, info] of model.nodes.entries()) {
    if (info.mesh === null) continue;
    for (const [ordinal, morph] of (model.meshes?.[info.mesh]?.morphTargets ?? []).entries())
      targets.push({
        id: `morph:node:${node}:${ordinal}`,
        label: `${morph.name || '—'} · Node ${info.name || '#' + (node + 1)} [${node + 1}] / ${ordinal + 1}`,
        target: { kind: 'morph', target: { node, ordinal } },
      });
  }
  return targets;
}

export function bindingForTarget(
  target: ModelBindingTarget,
  bindingKey: string,
  sourceRevision: string,
  imageId?: string,
): ModelBinding {
  const value = target.target;
  if (value.kind === 'morph')
    return {
      ...value,
      bindingKey,
      ...('ordinal' in value.target ? { sourceRevision } : {}),
    };
  const selectors =
    value.kind === 'node'
      ? [value.scene, ...value.path]
      : value.kind === 'clip'
        ? [value.clip]
        : [value.sourceMaterial];
  const pin = selectors.some((part) => part.occurrence !== undefined) ? { sourceRevision } : {};
  return {
    ...value,
    bindingKey,
    ...pin,
    ...(value.kind === 'material' && imageId
      ? {
          textureOverrides: { baseColor: { $ref: { collection: 'assets' as const, id: imageId } } },
        }
      : {}),
  };
}

// Replace a binding in place: consumers continue referring to its public key.
// A single patch also keeps dependency-graph publication and Undo/Redo atomic.
export function modelBindingPatch(
  assetId: string,
  data: AssetData,
  key: string,
  next: ModelBinding | null,
): JsonPatchOperation[] {
  if (data.kind !== 'model') throw new Error('Invalid Model Binding edit.');
  const bindings = [...(data.modelBindings ?? [])];
  const index = bindings.findIndex((binding) => binding.bindingKey === key);
  if (
    next &&
    next.bindingKey !== key &&
    (index < 0 ||
      next.kind !== 'morph' ||
      bindings.some((binding) => binding.bindingKey === next.bindingKey))
  )
    throw new Error('Invalid or duplicate Model Binding key.');
  if (index >= 0 && next && bindings[index]!.kind !== next.kind)
    throw new Error('Cannot change the kind of an existing Model Binding.');
  if (index < 0) {
    if (!next) return [];
    bindings.push(next);
  } else if (next) bindings[index] = next;
  else bindings.splice(index, 1);
  if (!parseAssetData({ ...data, modelBindings: bindings }))
    throw new Error('Invalid Model Binding data.');
  return [
    {
      op: data.modelBindings === undefined ? 'add' : 'replace',
      path: buildJsonPointer(['assets', assetId, 'data', 'modelBindings']),
      value: toJsonValue(bindings),
    },
  ];
}

export function modelStageImportPatches(
  project: AuthoringProject,
  assetId: string,
  plan: Extract<ModelStageImportPlan, { ok: true }>,
): JsonPatchOperation[] {
  const data = parseAssetData(project.assets[assetId]?.data);
  const { normalizedStage, modelBindings } = plan.fields;
  if (!data || data.kind !== 'model' || project.stages[normalizedStage.id])
    throw new Error('Model Stage import no longer applies to the working Project.');
  const previous = data.modelBindings ?? [];
  if (
    previous.length > modelBindings.length ||
    previous.some((binding, index) => !jsonValuesEqual(binding, modelBindings[index]))
  )
    throw new Error('Model Stage import would change an existing binding.');
  const patches: JsonPatchOperation[] = [
    {
      op: 'add',
      path: buildJsonPointer(['stages', normalizedStage.id]),
      value: toJsonValue(normalizedStage),
    },
  ];
  if (previous.length !== modelBindings.length) {
    patches.push({
      op: data.modelBindings === undefined ? 'add' : 'replace',
      path: buildJsonPointer(['assets', assetId, 'data', 'modelBindings']),
      value: toJsonValue(modelBindings),
    });
  }
  return patches;
}
