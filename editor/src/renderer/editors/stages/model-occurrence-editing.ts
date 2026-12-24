import type { ModelInspectionMetadata } from '../../../shared/model-asset-inspection';
import type { ModelBinding } from '../../../shared/project-schema/authoring-assets';
import type { StageNodeData } from '../../../shared/project-schema/authoring-spatial';

export type ModelAttachment = NonNullable<StageNodeData['model']>;
export type ModelSelector = { key: string; index: number; label: string };
export type ModelMorphOption = {
  key: string;
  label: string;
  targets: { node: number; target: number }[];
  defaultWeight: number;
};

// Names fan out over the selected meshes; a duplicate within any one mesh
// requires an ordinal binding pinned to this particular source revision.
export function modelMorphOptions(
  model: ModelInspectionMetadata,
  bindings: readonly ModelBinding[],
  nodes: readonly number[],
): ModelMorphOption[] {
  const meshes = new Set(
    nodes.flatMap((node) => {
      const mesh = model.nodes[node]?.mesh;
      return mesh == null ? [] : [mesh];
    }),
  );
  const names = new Set<string>();
  for (const mesh of meshes)
    for (const target of model.meshes?.[mesh]?.morphTargets ?? [])
      if (target.name) names.add(target.name);
  const byName = (name: string) => {
    const targets: ModelMorphOption['targets'] = [];
    for (const node of new Set(nodes)) {
      const mesh = model.nodes[node]?.mesh;
      if (mesh == null) continue;
      const matches = (model.meshes?.[mesh]?.morphTargets ?? []).flatMap((target, index) =>
        target.name === name ? [index] : [],
      );
      if (matches.length > 1) return [];
      if (matches.length === 1) targets.push({ node, target: matches[0]! });
    }
    return targets;
  };
  const option = (key: string, label: string, targets: ModelMorphOption['targets']) =>
    targets.length
      ? [
          {
            key,
            label,
            targets,
            defaultWeight:
              model.nodes[targets[0]!.node]?.morphWeights?.[targets[0]!.target] ??
              model.meshes?.[model.nodes[targets[0]!.node]!.mesh!]?.morphTargets[targets[0]!.target]
                ?.defaultWeight ??
              0,
          },
        ]
      : [];
  const bound = bindings.flatMap((binding) => {
    if (binding.kind !== 'morph') return [];
    const selector = binding.target;
    if ('name' in selector)
      return option(
        binding.bindingKey,
        binding.bindingKey + ' · ' + selector.name,
        byName(selector.name),
      );
    if (binding.sourceRevision !== model.sourceRevision) return [];
    const mesh =
      'mesh' in selector
        ? selector.mesh
        : nodes.includes(selector.node)
          ? model.nodes[selector.node]?.mesh
          : null;
    if (mesh == null || !meshes.has(mesh) || !model.meshes?.[mesh]?.morphTargets[selector.ordinal])
      return [];
    return option(
      binding.bindingKey,
      binding.bindingKey,
      [...new Set(nodes)]
        .filter((node) =>
          'node' in selector ? node === selector.node : model.nodes[node]?.mesh === mesh,
        )
        .map((node) => ({ node, target: selector.ordinal })),
    );
  });
  const keys = new Set(bindings.map((binding) => binding.bindingKey));
  return [
    ...bound,
    ...[...names].flatMap((name) => (keys.has(name) ? [] : option(name, name, byName(name)))),
  ];
}

export function modelDrawableConflict(node: StageNodeData): boolean {
  return !!(
    node.mesh ||
    node.visual ||
    node.visualOutput ||
    node.visualColor ||
    node.text ||
    node.layoutSurface ||
    node.canvasLayout ||
    node.flatten
  );
}

export function modelSceneIndex(
  model: ModelInspectionMetadata,
  scene?: string,
  ordinal?: ModelAttachment['sceneOrdinal'],
): number | null {
  if (ordinal)
    return scene === undefined &&
      ordinal.sourceRevision === model.sourceRevision &&
      model.scenes[ordinal.index]
      ? ordinal.index
      : null;
  if (scene === undefined) return model.defaultScene ?? (model.scenes.length === 1 ? 0 : null);
  const matches = model.scenes.flatMap((item, i) => (item.name === scene ? [i] : []));
  return matches.length === 1 ? matches[0]! : null;
}

function subtree(model: ModelInspectionMetadata, roots: readonly number[]): number[] {
  const seen = new Set<number>();
  function visit(index: number) {
    if (seen.has(index)) throw new Error('Model roots overlap.');
    const node = model.nodes[index];
    if (!node) throw new Error('Model node is missing.');
    seen.add(index);
    node.children.forEach(visit);
  }
  roots.forEach(visit);
  return [...seen];
}

// Match native binding-first resolution. Never offer a direct name shadowed by
// a binding or a duplicate name; ordinal targets require an authored binding.
export function modelOccurrenceSelectors(
  model: ModelInspectionMetadata,
  bindings: readonly ModelBinding[],
  scene: number,
) {
  const sceneNodes = subtree(model, model.scenes[scene]?.roots ?? []);
  const sceneNodeSet = new Set(sceneNodes);
  const sceneClips = model.clips.flatMap((clip, i) =>
    clip.channels.some(({ node }) => sceneNodeSet.has(node)) ||
    clip.morphChannels?.some(({ node }) => sceneNodeSet.has(node))
      ? [i]
      : [],
  );
  const slots = [
    ...new Set(sceneNodes.flatMap((index) => model.nodes[index]!.textureMaterials)),
  ].sort((a, b) => a - b);
  const keys = new Set(bindings.map(({ bindingKey }) => bindingKey));
  const resolvedBindings = new Map(model.bindings.map((item) => [item.bindingKey, item]));
  function selectors(
    kind: ModelBinding['kind'],
    indices: number[],
    items: readonly { name: string }[],
  ) {
    const counts = new Map<string, number>();
    const available = new Set(indices);
    for (const index of indices) {
      const name = items[index]!.name;
      counts.set(name, (counts.get(name) ?? 0) + 1);
    }
    const direct = indices.flatMap((index) => {
      const name = items[index]!.name;
      return name && !keys.has(name) && counts.get(name) === 1
        ? [{ key: name, index, label: name }]
        : [];
    });
    const bound = bindings.flatMap((binding) => {
      if (binding.kind !== kind) return [];
      const resolved = resolvedBindings.get(binding.bindingKey);
      const index = resolved?.resolvedIndex;
      return index !== undefined &&
        available.has(index) &&
        (kind !== 'node' || resolved?.resolvedScene === scene)
        ? [
            {
              key: binding.bindingKey,
              index,
              label: binding.bindingKey + ' · ' + (items[index]!.name || '#' + index),
            },
          ]
        : [];
    });
    return [...bound, ...direct];
  }
  return {
    nodes: selectors('node', sceneNodes, model.nodes),
    clips: selectors('clip', sceneClips, model.clips),
    textures: selectors('material', slots, model.materials),
    morphs: modelMorphOptions(model, bindings, sceneNodes),
  };
}

export function resolveModelOccurrenceEditor(
  model: ModelInspectionMetadata,
  bindings: readonly ModelBinding[],
  attachment: ModelAttachment,
) {
  if (model.animationOnly) throw new Error('An animation-only Model Asset cannot be attached.');
  const scene = modelSceneIndex(model, attachment.scene, attachment.sceneOrdinal);
  if (scene === null) throw new Error('Select a unique glTF scene.');
  const selectors = modelOccurrenceSelectors(model, bindings, scene);
  const resolve = (options: ModelSelector[], key: string) => {
    const selected = options.find((item) => item.key === key);
    if (!selected) throw new Error('Unresolved Model selector: ' + key);
    return selected.index;
  };
  const unique = (options: ModelSelector[], keys: string[]) => {
    const indices = keys.map((key) => resolve(options, key));
    if (new Set(indices).size !== indices.length)
      throw new Error('Model selectors resolve to the same target.');
    return indices;
  };
  const roots =
    attachment.roots?.map((key) => resolve(selectors.nodes, key)) ?? model.scenes[scene]!.roots;
  const included = new Set(subtree(model, roots));
  const excluded = new Set(unique(selectors.clips, attachment.excludedClips ?? []));
  let locked: number | undefined;
  if (attachment.rootTransformMode === 'stage-owned') {
    if (roots.length !== 1 || !model.nodes[roots[0]!]!.decomposable)
      throw new Error('A stage-owned Model must select one decomposable root.');
    locked = roots[0]!;
    if (
      model.clips.some(
        (clip, i) => !excluded.has(i) && clip.channels.some((channel) => channel.node === locked),
      )
    )
      throw new Error('A non-excluded Model Clip targets the stage-owned root.');
  }
  const nodes = selectors.nodes.filter(({ index }) => included.has(index));
  const writable = nodes.filter(
    ({ index }) => index !== locked && model.nodes[index]!.decomposable,
  );
  unique(writable, Object.keys(attachment.nodeOverrides ?? {}));
  unique(writable, Object.keys(attachment.nodeVisibility ?? {}));
  const morphs = modelMorphOptions(model, bindings, [...included]);
  for (const key of Object.keys(attachment.morphWeights ?? {}))
    if (!morphs.some((option) => option.key === key))
      throw new Error('Unresolved Model morph selector: ' + key);
  const clips = selectors.clips.filter(
    ({ index }) =>
      !excluded.has(index) &&
      (model.clips[index]!.channels.length > 0 || !!model.clips[index]!.morphChannels?.length) &&
      model.clips[index]!.durationSeconds > 0 &&
      model.clips[index]!.channels.every(
        ({ node }) => included.has(node) && node !== locked && model.nodes[node]!.decomposable,
      ) &&
      (model.clips[index]!.morphChannels ?? []).every(({ node }) => included.has(node)),
  );
  const writers = new Set<string>();
  const occupiedLayers = new Set<number>();
  for (const entry of attachment.clips ?? []) {
    const index = entry.clipAsset ? undefined : resolve(clips, entry.clip);
    if (entry.clipAsset && !model.meta)
      throw new Error('External VRMA clips require a VRM avatar.');
    const layer = entry.layer ?? 0;
    if (!Number.isInteger(layer) || layer < 0 || layer > 7)
      throw new Error('Model layer must be in [0, 7].');
    unique(writable, entry.mask ?? []);
    if (layer !== 0) {
      if (occupiedLayers.has(layer)) throw new Error('Model layer already has a writer.');
      occupiedLayers.add(layer);
      continue;
    }
    // The native compiler certifies retargeted channel ownership against the
    // actual external library; local clip metadata cannot prove that mapping.
    if (index === undefined) continue;
    for (const channel of model.clips[index]!.channels) {
      const key = JSON.stringify([channel.node, channel.path]);
      if (writers.has(key)) throw new Error('Model clips have overlapping channel writers.');
      writers.add(key);
    }
    for (const channel of model.clips[index]!.morphChannels ?? []) {
      const key = JSON.stringify(['morph', channel.node, channel.target]);
      if (writers.has(key)) throw new Error('Model clips have overlapping channel writers.');
      writers.add(key);
    }
  }
  const includedSlots = new Set(
    [...included].flatMap((index) => model.nodes[index]!.textureMaterials),
  );
  const textures = selectors.textures.filter(({ index }) => includedSlots.has(index));
  unique(textures, [
    ...new Set([
      ...Object.keys(attachment.materialOverrides ?? {}),
      ...Object.keys(attachment.textureOverrides ?? {}),
    ]),
  ]);
  return {
    ...selectors,
    textures,
    morphs,
    nodes,
    writable,
    clips,
    rootOptions: selectors.nodes,
    allClips: selectors.clips,
    scene,
    roots,
  };
}

type Vec3 = [number, number, number];
type SpatialTransform = NonNullable<StageNodeData['transform']>;
type Matrix = number[];
const identity = [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1];
function multiply(a: Matrix, b: Matrix): Matrix {
  return Array.from({ length: 16 }, (_, i) => {
    const row = i % 4;
    const column = Math.floor(i / 4);
    return [0, 1, 2, 3].reduce((sum, k) => sum + a[k * 4 + row]! * b[column * 4 + k]!, 0);
  });
}
function linear(m: Matrix, v: Vec3): Vec3 {
  return [0, 1, 2].map((row) => m[row]! * v[0] + m[4 + row]! * v[1] + m[8 + row]! * v[2]) as Vec3;
}
function matrix(t: SpatialTransform): Matrix {
  const [x, y, z] = (t.rotationDeg ?? [0, 0, 0]).map((v) => (v * Math.PI) / 180);
  const sx = Math.sin(x!),
    cx = Math.cos(x!),
    sy = Math.sin(y!),
    cy = Math.cos(y!),
    sz = Math.sin(z!),
    cz = Math.cos(z!);
  const r = multiply(
    multiply(
      [cy, 0, -sy, 0, 0, 1, 0, 0, sy, 0, cy, 0, 0, 0, 0, 1],
      [1, 0, 0, 0, 0, cx, sx, 0, 0, -sx, cx, 0, 0, 0, 0, 1],
    ),
    [cz, sz, 0, 0, -sz, cz, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1],
  );
  const scale = t.scale ?? [1, 1, 1];
  for (let c = 0; c < 3; c++)
    for (let row = 0; row < 3; row++) r[c * 4 + row] = r[c * 4 + row]! * scale[c]!;
  const offset = linear(r, t.pivot ?? [0, 0, 0]);
  for (let i = 0; i < 3; i++) r[12 + i] = (t.position?.[i] ?? 0) - offset[i]!;
  return r;
}
function determinant(m: Matrix) {
  return (
    m[0]! * (m[5]! * m[10]! - m[9]! * m[6]!) -
    m[4]! * (m[1]! * m[10]! - m[9]! * m[2]!) +
    m[8]! * (m[1]! * m[6]! - m[5]! * m[2]!)
  );
}
function inverse(m: Matrix): Matrix {
  const d = determinant(m);
  if (!Number.isFinite(d) || d === 0) throw new Error('Model root transform is singular.');
  const a = m[0]!,
    b = m[4]!,
    c = m[8]!,
    e = m[1]!,
    f = m[5]!,
    g = m[9]!,
    h = m[2]!,
    i = m[6]!,
    j = m[10]!;
  const r = [
    (f * j - g * i) / d,
    (g * h - e * j) / d,
    (e * i - f * h) / d,
    0,
    (c * i - b * j) / d,
    (a * j - c * h) / d,
    (b * h - a * i) / d,
    0,
    (b * g - c * f) / d,
    (c * e - a * g) / d,
    (a * f - b * e) / d,
    0,
    0,
    0,
    0,
    1,
  ];
  const t = linear(r, [-m[12]!, -m[13]!, -m[14]!]);
  r.splice(12, 3, ...t);
  return r;
}
function decompose(m: Matrix, previous: SpatialTransform): SpatialTransform {
  const scale = [0, 1, 2].map((c) => Math.hypot(...m.slice(c * 4, c * 4 + 3))) as Vec3;
  if (scale.some((v) => !Number.isFinite(v) || v < 1e-6))
    throw new Error('Root promotion would produce a singular Stage transform.');
  if (determinant(m) < 0) scale[0] *= -1;
  const r = [...identity];
  for (let c = 0; c < 3; c++)
    for (let row = 0; row < 3; row++) r[c * 4 + row] = m[c * 4 + row]! / scale[c]!;
  const x = Math.asin(Math.max(-1, Math.min(1, -r[9]!)));
  const y = Math.abs(Math.cos(x)) > 1e-5 ? Math.atan2(r[8]!, r[10]!) : Math.atan2(-r[2]!, r[0]!);
  const z = Math.abs(Math.cos(x)) > 1e-5 ? Math.atan2(r[1]!, r[5]!) : 0;
  const pivot = previous.pivot ?? [0, 0, 0];
  const offset = linear(m, pivot);
  const next = {
    ...previous,
    position: [m[12]! + offset[0], m[13]! + offset[1], m[14]! + offset[2]] as Vec3,
    rotationDeg: [x, y, z].map((v) => (v * 180) / Math.PI) as Vec3,
    scale,
  };
  if (
    matrix(next).some((value, i) => Math.abs(value - m[i]!) > 1e-5 * Math.max(1, Math.abs(m[i]!)))
  )
    throw new Error('Root promotion would shear the Stage transform.');
  return next;
}

export function modelNodeRestChannels(
  node: ModelInspectionMetadata['nodes'][number] | undefined,
): SpatialTransform | undefined {
  if (!node?.decomposable) return undefined;
  if (node.restTransform) return node.restTransform;
  if (!node.localMatrix) return undefined;
  try {
    return decompose(node.localMatrix, {});
  } catch {
    return undefined;
  }
}

// The selected subtree's own rest matrix is relative to the Stage Node.
// Transfer it exactly once; do not include omitted glTF ancestors a second time.
export function modelRootOwnershipTransform(
  metadata: ModelInspectionMetadata,
  bindings: readonly ModelBinding[],
  node: StageNodeData,
  next: ModelAttachment,
): SpatialTransform | undefined {
  const before = node.model;
  if (!before) return undefined;
  const wasOwned = before.rootTransformMode === 'stage-owned';
  const willOwn = next.rootTransformMode === 'stage-owned';
  if (!wasOwned && !willOwn) return undefined;
  // A deliberate repair of a stale scene pin retains the authored Stage transform.
  // Its previous rest frame is no longer available, so never attempt to lift it again.
  if (
    wasOwned &&
    willOwn &&
    before.sceneOrdinal &&
    before.sceneOrdinal.sourceRevision !== metadata.sourceRevision &&
    JSON.stringify(before.roots) === JSON.stringify(next.roots)
  ) {
    resolveModelOccurrenceEditor(metadata, bindings, next);
    return undefined;
  }
  const old = resolveModelOccurrenceEditor(metadata, bindings, before);
  const after = resolveModelOccurrenceEditor(metadata, bindings, next);
  if (old.scene !== after.scene || JSON.stringify(old.roots) !== JSON.stringify(after.roots))
    throw new Error('Switch to model-owned before changing promoted roots or scenes.');
  if (wasOwned === willOwn) return undefined;
  if (
    (node.transform?.billboard && node.transform.billboard !== 'none') ||
    Object.keys(node.bindings ?? {}).some((key) => key.startsWith('transform.'))
  )
    throw new Error('Root ownership cannot change a bound or billboard Stage transform.');
  const root = metadata.nodes[after.roots[0]!]!;
  if (!root.localMatrix || !root.decomposable)
    throw new Error('Pinned Model root rest transform is unavailable.');
  const previous = node.transform ?? {};
  return decompose(
    multiply(matrix(previous), willOwn ? root.localMatrix : inverse(root.localMatrix)),
    previous,
  );
}
