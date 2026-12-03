import type { PatchAck } from '../../main/services/native-authoring-worker-contract';
import {
  nativeDirtyPathsForOwner,
  type NativeDirtyOwnerPaths,
} from '../../shared/native-dirty-owner-paths';
import { buildJsonPointer, parseJsonPointer } from './json-pointer';
import { PROJECT_SETTINGS_OWNED_PATHS, EXPORT_PROFILE_OWNED_PATHS } from './save-unit-registry';

const autosavePaths = [...PROJECT_SETTINGS_OWNED_PATHS, ...EXPORT_PROFILE_OWNED_PATHS];

export interface NativeDirtyIndex {
  readonly ownerPaths: NativeDirtyOwnerPaths;
  readonly owners: ReadonlySet<string>;
  readonly paths: ReadonlySet<string>;
  readonly ancestors: ReadonlySet<string>;
  readonly manualDirty: boolean;
  readonly instancePaths: ReadonlySet<string>;
}

export function createNativeDirtyIndex(ownerPaths: NativeDirtyOwnerPaths): NativeDirtyIndex {
  const paths = new Set(Object.values(ownerPaths).flat());
  const ancestors = new Set<string>();
  const instancePaths = new Set<string>();
  let manualDirty = false;
  for (const path of paths) {
    const segments = parseJsonPointer(path);
    if (segments[0] === 'interactableInstances')
      instancePaths.add(buildJsonPointer(segments.slice(0, 2)));
    else if (!autosavePaths.some((root) => path === root || path.startsWith(root + '/')))
      manualDirty = true;
    for (let length = 0; length <= segments.length; length++)
      ancestors.add(buildJsonPointer(segments.slice(0, length)));
  }
  return {
    ownerPaths,
    owners: new Set(Object.keys(ownerPaths)),
    paths,
    ancestors,
    manualDirty,
    instancePaths,
  };
}

/** Work is bounded by dirty owners, not the Project's record inventory. */
export function updateNativeDirtyIndex(
  index: NativeDirtyIndex | null,
  ack: PatchAck,
): NativeDirtyIndex | null {
  if (!index || !ack.accepted) return index;
  let next: Record<string, readonly string[]> | undefined;
  for (const owner of ack.affectedRecords) {
    const before = index.ownerPaths[owner];
    const after = ack.dirtyOwnerUpdates[owner]?.dirty
      ? nativeDirtyPathsForOwner(owner, ack.affectedSnapshots[owner])
      : undefined;
    if (
      before === after ||
      (before &&
        after &&
        before.length === after.length &&
        before.every((path, i) => path === after[i]))
    )
      continue;
    next ??= { ...index.ownerPaths };
    if (after) next[owner] = after;
    else delete next[owner];
  }
  return next ? createNativeDirtyIndex(next) : index;
}

/** Pointer depth, rather than collection size, bounds a Save-unit query. */
export function nativePathIsDirty(index: NativeDirtyIndex, path: string): boolean {
  if (index.ancestors.has(path)) return true;
  const segments = parseJsonPointer(path);
  for (let length = segments.length - 1; length >= 0; length--) {
    const ancestor = buildJsonPointer(segments.slice(0, length));
    // Shared editor metadata containers can themselves be empty; a change to
    // such a container alone does not imply a change to every record tab.
    if (
      ancestor === '/editor/recordMetadata' ||
      (segments[0] === 'editor' && segments[1] === 'recordMetadata' && length === 3)
    )
      continue;
    if (index.paths.has(ancestor)) return true;
  }
  return false;
}
