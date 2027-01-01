import type { MotionSegmentData } from '../../../shared/project-schema/authoring-motion-tracks';
import {
  ambientMotionBindingFields,
  ambientMotionBindingTarget,
  MAX_AMBIENT_MOTION_ENTRIES,
  type AmbientMotionEntryData,
  type StageNodeData,
} from '../../../shared/project-schema/authoring-spatial';
import { removeAmbientEntry } from './ambient-motion-editing';
import { normalizeTrack, type InlineTrack, type Target } from './motion-track-editing';
import { uniqueSpatialId } from './spatial-record-editing';
import { findNodeAtPath, pathStartsWith, rewriteMotionSegment } from './stage-tree-refactoring';

type Path = readonly string[];
type Keep = (target: Target) => boolean;

/** Starts a segment later. Its lanes hold their first value during the wait. */
function delay(segment: MotionSegmentData, ms: number): MotionSegmentData {
  if (ms === 0) return segment;
  const durationMs = segment.durationMs + ms;
  switch (segment.type) {
    case 'keyframes':
      return {
        ...segment,
        durationMs,
        frames: segment.frames.map((frame) => ({ ...frame, timeMs: frame.timeMs + ms })),
      };
    case 'oscillate': {
      const { periodMs } = segment;
      const phase = ((((segment.phaseOffsetMs ?? 0) - ms) % periodMs) + periodMs) % periodMs;
      return { ...segment, durationMs, phaseOffsetMs: phase };
    }
    case 'wait':
      return { ...segment, durationMs };
    case 'modelClip':
      return {
        type: 'sequence',
        durationMs,
        children: [{ type: 'wait', durationMs: ms }, segment],
      };
    case 'sequence':
      return {
        ...segment,
        durationMs,
        children: segment.children.map((child, index) => (index ? child : delay(child, ms))),
      };
    default:
      return {
        ...segment,
        durationMs,
        children: segment.children.map((child) => delay(child, ms)),
      };
  }
}

/** Removes the lanes that `keep` refuses. The other lanes keep their times. */
function keepLanes(segment: MotionSegmentData, keep: Keep): MotionSegmentData | null {
  if (segment.type === 'wait') return segment;
  if (!('children' in segment)) return keep(segment.target) ? segment : null;
  if (segment.type === 'stagger') {
    const { stepMs, targets, durationMs } = segment;
    const items = targets?.length
      ? targets.map((target) =>
          keep(target) ? ({ ...segment.children[0]!, target } as MotionSegmentData) : null,
        )
      : segment.children.map((child) => keepLanes(child, keep));
    if (items.every((item) => item !== null))
      return targets?.length ? segment : { ...segment, children: items as MotionSegmentData[] };
    const children = items.flatMap((item, index) => (item ? [delay(item, index * stepMs)] : []));
    return children.length ? { type: 'parallel', durationMs, children } : null;
  }
  const children: MotionSegmentData[] = [];
  let gap = 0;
  for (const child of segment.children) {
    const kept = keepLanes(child, keep);
    if (segment.type === 'parallel') {
      if (kept) children.push(kept);
      continue;
    }
    if (!kept) {
      gap += child.durationMs;
      continue;
    }
    const previous = children.at(-1);
    if (gap && previous) {
      // A longer group makes its last values hold, as they did before.
      children[children.length - 1] = {
        type: 'parallel',
        durationMs: previous.durationMs + gap,
        children: [previous],
      };
      children.push(kept);
    } else children.push(delay(kept, gap));
    gap = 0;
  }
  return children.length ? { ...segment, children } : null;
}

const targetsIn = (paths: readonly Path[]): Keep => {
  return (target) => target !== 'self' && paths.some((path) => pathStartsWith(target, path));
};

function reducedTrack(track: InlineTrack, keep: Keep): InlineTrack | null {
  const root = keepLanes(track.root, keep);
  return root && normalizeTrack({ ...track, root });
}

function mapNodes(
  nodes: readonly StageNodeData[],
  change: (node: StageNodeData) => StageNodeData,
): StageNodeData[] {
  return nodes.map((node) => {
    const next = change(node);
    if (!next.children?.length) return next;
    const children = mapNodes(next.children, change);
    return children.some((child, index) => child !== next.children![index])
      ? { ...next, children }
      : next;
  });
}

function withPatch(node: StageNodeData, patch: Partial<StageNodeData>): StageNodeData {
  const next = { ...node, ...patch };
  for (const key of Object.keys(patch) as (keyof StageNodeData)[])
    if (next[key] === undefined) delete next[key];
  return next;
}

/** Points the entries that play these inline tracks at a new ID, or removes them. */
export function changeInlineEntries(
  nodes: readonly StageNodeData[],
  changes: ReadonlyMap<string, string | null>,
): StageNodeData[] {
  if (!changes.size) return [...nodes];
  return mapNodes(nodes, (node) => {
    let next = node;
    for (const entry of node.motion ?? []) {
      const id = entry.track?.kind === 'inline' ? changes.get(entry.track.id) : undefined;
      if (id === undefined) continue;
      next = withPatch(
        next,
        id === null
          ? removeAmbientEntry(next, entry.id)
          : {
              motion: next.motion!.map((item) =>
                item.id === entry.id ? { ...item, track: { kind: 'inline', id } } : item,
              ),
            },
      );
    }
    return next;
  });
}

/** Removes the lanes of deleted Nodes, the tracks this empties, and the entries that played them. */
export function removeNodeTracks(
  nodes: readonly StageNodeData[],
  motionTracks: readonly InlineTrack[] | undefined,
  deleted: readonly Path[],
): { nodes: StageNodeData[]; motionTracks: InlineTrack[] | undefined } {
  const gone = targetsIn(deleted);
  const emptied = new Map<string, null>();
  const kept = motionTracks?.flatMap((track) => {
    if (!mentions(track.root, gone)) return [track];
    const next = reducedTrack(track, (target) => !gone(target));
    if (!next) emptied.set(track.id, null);
    return next ? [next] : [];
  });
  return {
    nodes: changeInlineEntries(nodes, emptied),
    motionTracks: kept?.length ? kept : undefined,
  };
}

function mentions(segment: MotionSegmentData, wanted: Keep): boolean {
  if (segment.type === 'wait') return false;
  if (!('children' in segment)) return wanted(segment.target);
  return segment.type === 'stagger' && segment.targets?.length
    ? segment.targets.some(wanted)
    : segment.children.some((child) => mentions(child, wanted));
}

export function playersOf(nodes: readonly StageNodeData[], track: string) {
  const found: { node: StageNodeData; entry: AmbientMotionEntryData }[] = [];
  mapNodes(nodes, (node) => {
    for (const entry of node.motion ?? [])
      if (entry.track?.kind === 'inline' && entry.track.id === track) found.push({ node, entry });
    return node;
  });
  return found;
}

/**
 * Gives a copied Node its own copy of each inline track that animates the original. A track that
 * another Node plays gets an entry on the copy, so that deleting the copy also removes it.
 */
export function copyNodeTracks(
  before: readonly StageNodeData[],
  copy: StageNodeData,
  motionTracks: readonly InlineTrack[] | undefined,
  /** Original and copied path of each Node in the subtree, parents first. */
  paths: readonly { oldPath: Path; newPath: Path }[],
): { copy: StageNodeData; motionTracks: InlineTrack[] | undefined } {
  if (!motionTracks) return { copy, motionTracks };
  const inside = targetsIn([paths[0]!.oldPath]);
  const taken = motionTracks.map((track) => track.id);
  const copies: InlineTrack[] = [];
  const changes = new Map<string, string | null>();
  for (const track of motionTracks) {
    const kept = mentions(track.root, inside) ? reducedTrack(track, inside) : null;
    if (!kept) {
      // The copy must not animate the original's targets a second time.
      changes.set(track.id, null);
      continue;
    }
    const id = uniqueSpatialId(track.id, taken);
    taken.push(id);
    changes.set(track.id, id);
    let { root } = kept;
    for (const { oldPath, newPath } of [...paths].reverse())
      root = rewriteMotionSegment(root, oldPath, newPath);
    copies.push({ ...kept, id, root });
  }
  const original = findNodeAtPath(before, paths[0]!.oldPath);
  let next = changeInlineEntries([copy], changes)[0]!;
  for (const track of motionTracks) {
    const id = changes.get(track.id);
    if (!id || (original && playersOf([original], track.id).length)) continue;
    const player = playersOf(before, track.id)[0];
    if (!player) continue;
    const entries = next.motion ?? [];
    if (entries.length >= MAX_AMBIENT_MOTION_ENTRIES)
      throw new Error(
        `The copy cannot play Motion Track '${track.id}' because a Stage Node holds at most ${MAX_AMBIENT_MOTION_ENTRIES} ambient entries.`,
      );
    const entryId = uniqueSpatialId(
      player.entry.id,
      entries.map((entry) => entry.id),
    );
    const bindings = { ...next.bindings };
    for (const field of ambientMotionBindingFields) {
      const binding = player.node.bindings?.[ambientMotionBindingTarget(player.entry.id, field)];
      if (binding !== undefined) bindings[ambientMotionBindingTarget(entryId, field)] = binding;
    }
    next = withPatch(next, {
      motion: [...entries, { ...player.entry, id: entryId, track: { kind: 'inline', id } }],
      ...(Object.keys(bindings).length ? { bindings } : {}),
    });
  }
  return { copy: next, motionTracks: [...motionTracks, ...copies] };
}
