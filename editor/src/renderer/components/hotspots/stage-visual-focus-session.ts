import { jsonValuesEqual, toJsonValue, type JsonValue } from '@/project/json-value';
import { spatialEditOwner } from '@/project/spatial-edit-owner';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import type { StageNodeData } from '../../../shared/project-schema/authoring-spatial';

export type StageVisualRegion = NonNullable<StageNodeData['inputRegions']>[number];
export type StageVisualRegionStorage = 'single' | 'named';

export interface StageVisualFocusOrigin {
  stageId: string;
  nodePath: readonly string[];
}

export interface StageVisualFocusBaseline {
  origin: StageVisualFocusOrigin;
  storage: StageVisualRegionStorage;
  source: JsonValue;
  visual: NonNullable<StageNodeData['visual']>;
  bounds: NonNullable<StageNodeData['bounds']>;
  regions: readonly StageVisualRegion[];
}

export type StageVisualFocusResult =
  | { ok: true; nodes: StageNodeData[]; regions: StageVisualRegion[] }
  | { ok: false; reason: 'stale-source' | 'stale-mask' | 'conflict' | 'invalid-region' };

function equal(left: unknown, right: unknown): boolean {
  // Unlike toJsonValue, JSON serialization drops absent optional fields.
  const normalize = (value: unknown) =>
    value === undefined ? undefined : toJsonValue(JSON.parse(JSON.stringify(value)));
  return jsonValuesEqual(normalize(left), normalize(right));
}

function findNode(nodes: readonly StageNodeData[], path: readonly string[]): StageNodeData | null {
  if (!path.length) return null;
  const node = nodes.find((candidate) => candidate.id === path[0]);
  if (!node) return null;
  return path.length === 1 ? node : findNode(node.children ?? [], path.slice(1));
}

function replaceNode(
  nodes: StageNodeData[],
  path: readonly string[],
  replacement: StageNodeData,
): StageNodeData[] {
  return nodes.map((node) =>
    node.id !== path[0]
      ? node
      : path.length === 1
        ? replacement
        : { ...node, children: replaceNode(node.children ?? [], path.slice(1), replacement) },
  );
}

export function imageIdentity(project: AuthoringProject, assetId: string): JsonValue | null {
  const asset = project.assets[assetId]?.data;
  if (asset?.kind !== 'image' || !asset.imageMetadata) return null;
  return toJsonValue({
    source: asset.source,
    contentHash: asset.contentHash ?? null,
    byteSize: asset.byteSize ?? null,
    importedAt: asset.importedAt ?? null,
    thumbnailRevision: asset.preview?.thumbnailRevision ?? null,
    imageMetadata: asset.imageMetadata,
    sampling: asset.sampling ?? 'linear',
  });
}

export function visualSource(project: AuthoringProject, node: StageNodeData): JsonValue | null {
  const visual = node.visual;
  if (!visual || !node.bounds || node.mesh || node.composition) return null;
  if (visual.kind === 'image') {
    const image = imageIdentity(project, visual.image.$ref.id);
    return image
      ? toJsonValue({ visual, bounds: node.bounds, sourceUv: node.sourceUv ?? null, image })
      : null;
  }
  if (visual.kind === 'video') {
    const video = project.assets[visual.video.$ref.id]?.data;
    return video?.kind === 'video'
      ? toJsonValue({ visual, bounds: node.bounds, sourceUv: node.sourceUv ?? null, video })
      : null;
  }
  const animation = project.animations[visual.animation.$ref.id]?.data;
  if (!animation) return null;
  const frames = animation.motions.flatMap((motion) =>
    motion.kind === 'sprite-sequence'
      ? motion.frames.map((frame) => imageIdentity(project, frame.image.$ref.id))
      : [toJsonValue(project.assets[motion.video.$ref.id]?.data ?? null)],
  );
  if (frames.some((frame) => frame === null)) return null;
  return toJsonValue({
    visual,
    bounds: node.bounds,
    sourceUv: node.sourceUv ?? null,
    animation,
    frames,
  });
}

function readRegions(node: StageNodeData): StageVisualRegion[] | null {
  if (node.inputRegion && node.inputRegions) return null;
  const regions = node.inputRegion
    ? [{ ...node.inputRegion, id: node.id }]
    : (node.inputRegions ?? []);
  // World volumes are owned by the viewport editor, not image-space Focus.
  if (regions.some((region) => region.shape === 'box')) return null;
  return regions;
}

export function captureStageVisualFocus(
  project: AuthoringProject,
  origin: StageVisualFocusOrigin,
): StageVisualFocusBaseline | null {
  const stage = spatialEditOwner(project, 'stages', origin.stageId)?.record.data;
  if (stage?.kind !== 'stage' || stage.space !== 'canvas-2d') return null;
  const node = findNode(stage.nodes, origin.nodePath);
  if (!node) return null;
  const source = visualSource(project, node);
  const regions = readRegions(node);
  if (!source || !regions || !node.visual || !node.bounds) return null;
  return {
    origin,
    storage: node.inputRegion ? 'single' : 'named',
    source,
    visual: node.visual,
    bounds: node.bounds,
    regions,
  };
}

export type StageVisualMaskSources = Readonly<Record<string, JsonValue | null>>;

/** Capture a mask at the time it is first bound, never rebaseline a stale draft. */
export function captureStageVisualMasks(
  project: AuthoringProject,
  regions: readonly StageVisualRegion[],
  previous: StageVisualMaskSources = {},
): StageVisualMaskSources {
  const result = { ...previous };
  for (const region of regions) {
    const id = region.alphaMask?.$ref.id;
    if (id && !Object.hasOwn(result, id))
      Object.defineProperty(result, id, {
        value: imageIdentity(project, id),
        enumerable: true,
        configurable: true,
        writable: true,
      });
  }
  return result;
}

export function stageVisualMaskIssue(
  project: AuthoringProject,
  region: StageVisualRegion,
): 'missing-image' | 'indexed-requires-nearest' | 'indexed-requires-index' | null {
  const id = region.alphaMask?.$ref.id;
  const asset = id ? project.assets[id]?.data : undefined;
  if (id && (asset?.kind !== 'image' || !asset.imageMetadata)) return 'missing-image';
  if (region.maskMode !== 'indexed') return null;
  if (
    !id ||
    !region.maskIndex ||
    region.maskIndex < 1 ||
    region.maskIndex > 255 ||
    !Number.isInteger(region.maskIndex)
  )
    return 'indexed-requires-index';
  return asset?.sampling !== 'nearest' ? 'indexed-requires-nearest' : null;
}

// Treat coupled discriminants and payloads as one field, but allow independent
// tolerance, highlight and semantic changes to compose across concurrent edits.
const fieldGroups = [
  ['shape', 'rect', 'polygon', 'minimum', 'maximum'],
  ['alphaMask', 'alphaThreshold', 'maskMode', 'maskIndex', 'sampleVisualAlpha'],
  ['hitTolerance'],
  ['highlight'],
  ['cursor'],
  ['inputOrder'],
  ['target'],
  ['signal'],
] as const satisfies readonly (readonly (keyof StageVisualRegion)[])[];

function mergeRegion(
  base: StageVisualRegion,
  draft: StageVisualRegion,
  latest: StageVisualRegion,
): StageVisualRegion | null {
  const result = { ...latest };
  for (const group of fieldGroups) {
    const fields = (region: StageVisualRegion) => group.map((key) => region[key]);
    if (equal(fields(base), fields(draft))) continue;
    if (!equal(fields(base), fields(latest)) && !equal(fields(draft), fields(latest))) return null;
    for (const key of group) {
      if (draft[key] === undefined) delete (result as Partial<StageVisualRegion>)[key];
      else Object.assign(result, { [key]: draft[key] });
    }
  }
  return result;
}

export function mergeStageVisualRegions(
  base: readonly StageVisualRegion[],
  draft: readonly StageVisualRegion[],
  latest: readonly StageVisualRegion[],
): StageVisualRegion[] | null {
  const byId = (items: readonly StageVisualRegion[]) =>
    new Map(items.map((item) => [item.id, item]));
  const before = byId(base);
  const mine = byId(draft);
  const theirs = byId(latest);
  if (before.size !== base.length || mine.size !== draft.length || theirs.size !== latest.length)
    return null;
  const added = draft.filter((item) => !before.has(item.id));
  if (added.some((item) => theirs.has(item.id))) return null;
  for (const original of base) {
    const edited = mine.get(original.id);
    if (!theirs.has(original.id) && edited && !equal(original, edited)) return null;
  }
  const result: StageVisualRegion[] = [];
  for (const item of latest) {
    const original = before.get(item.id);
    if (!original) {
      result.push(item);
      continue;
    }
    const edited = mine.get(item.id);
    if (!edited) {
      if (!equal(original, item)) return null;
      continue;
    }
    const merged = mergeRegion(original, edited, item);
    if (!merged) return null;
    result.push(merged);
  }
  return [...result, ...added];
}

/** Pure projection shared by Done and eventual ephemeral preview. */
export function projectStageVisualFocus(
  project: AuthoringProject,
  baseline: StageVisualFocusBaseline,
  draft: readonly StageVisualRegion[],
  maskSources: StageVisualMaskSources,
): StageVisualFocusResult {
  const stage = spatialEditOwner(project, 'stages', baseline.origin.stageId)?.record.data;
  const latest = captureStageVisualFocus(project, baseline.origin);
  if (
    !stage ||
    !latest ||
    !equal(baseline.source, latest.source) ||
    baseline.storage !== latest.storage
  )
    return { ok: false, reason: 'stale-source' };
  for (const region of draft) {
    const id = region.alphaMask?.$ref.id;
    if (
      id &&
      (!Object.hasOwn(maskSources, id) || !equal(maskSources[id], imageIdentity(project, id)))
    )
      return { ok: false, reason: 'stale-mask' };
  }
  const regions = mergeStageVisualRegions(baseline.regions, draft, latest.regions);
  if (!regions) return { ok: false, reason: 'conflict' };
  if (
    regions.length > 128 ||
    (baseline.storage === 'single' && regions.length > 1) ||
    regions.some((region) => region.shape === 'box' || stageVisualMaskIssue(project, region))
  )
    return { ok: false, reason: 'invalid-region' };
  const node = findNode(stage.nodes, baseline.origin.nodePath)!;
  const { inputRegion: _single, inputRegions: _named, ...rest } = node;
  let replacement: StageNodeData = rest;
  if (baseline.storage === 'single' && regions[0]) {
    const { id: _id, ...region } = regions[0];
    replacement = { ...rest, inputRegion: region };
  } else if (baseline.storage === 'named' && (regions.length || node.inputRegions)) {
    replacement = { ...rest, inputRegions: regions };
  }
  return {
    ok: true,
    nodes: replaceNode(stage.nodes, baseline.origin.nodePath, replacement),
    regions,
  };
}
