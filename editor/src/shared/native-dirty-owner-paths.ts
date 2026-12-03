import { buildJsonPointer, parseJsonPointer } from './json-pointer';

/** Native-authenticated dirty physical owners and their logical Project paths.
 * Lifecycle replies carry the full table; PatchAck uses its existing deltas. */
export type NativeDirtyOwnerPaths = Readonly<Record<string, readonly string[]>>;

type OwnerEvidence = {
  source: unknown;
  baseline?: unknown;
  dirtyPatches: readonly { path: string }[];
};

function objectKeys(value: unknown): string[] {
  return value && typeof value === 'object' && !Array.isArray(value) ? Object.keys(value) : [];
}

function read(value: unknown, segments: readonly string[]): unknown {
  for (const segment of segments) {
    if (!value || typeof value !== 'object' || !Object.hasOwn(value, segment)) return undefined;
    value = (value as Record<string, unknown>)[segment];
  }
  return value;
}

/** Native's source diff can describe an added or removed subtree with one
 * parent patch. Expand only at shared-owner Save-unit boundaries, using the
 * affected owner's native source/baseline, not the renderer Project. */
export function nativeDirtyPathsForOwner(
  owner: string,
  snapshot: OwnerEvidence | null | undefined,
): string[] {
  const locale = /^i18n\/(locales|assets)\/([^/]+)\.yaml$/.exec(owner);
  const localizationPrefixes: Record<string, string[]> = {
    'i18n/project.yaml': ['localization'],
    'i18n/messages.yaml': ['localization'],
    'i18n/usage-notes.yaml': ['localization', 'usageNotes'],
    'i18n/tracking.yaml': ['localization', 'sourceMessageTracking'],
    'i18n/orphans.yaml': ['localization', 'orphanedMessages'],
  };
  const prefix =
    owner === 'project'
      ? []
      : locale
        ? ['localization', locale[1] === 'locales' ? 'translations' : 'assets', locale[2]!]
        : (localizationPrefixes[owner] ?? owner.split('/'));
  const paths = new Set<string>();
  function add(relative: string[]) {
    const expand =
      owner === 'editor'
        ? relative.length === 0 || (relative[0] === 'recordMetadata' && relative.length < 3)
        : owner === 'project' &&
          (relative.length === 0 ||
            (relative.length === 1 &&
              (relative[0] === 'export' || relative[0] === 'interactableInstances')));
    if (expand && snapshot) {
      const keys = new Set([
        ...objectKeys(read(snapshot.source, relative)),
        ...objectKeys(read(snapshot.baseline, relative)),
      ]);
      if (keys.size) {
        for (const key of keys) add([...relative, key]);
        return;
      }
    }
    paths.add(buildJsonPointer([...prefix, ...relative]));
  }
  const patches = snapshot?.dirtyPatches ?? [];
  for (const patch of patches) add(patch.path === '/' ? [] : parseJsonPointer(patch.path));
  if (!patches.length) add([]);
  return [...paths].sort();
}
