import { vi } from 'vite-plus/test';
import type { AuthoringProject } from '../../shared/project-schema/authoring-project';
import {
  authoringCollectionKeys,
  isAuthoringCollectionKey,
} from '../../shared/project-schema/authoring-collections';
import { useCommandStore } from '../commands/command-store';
import { applyJsonPatch, type JsonPatchOperation } from '../project/json-patch';
import { getJsonAtPointer, hasJsonAtPointer, parseJsonPointer } from '../project/json-pointer';
import { toJsonValue, type JsonValue } from '../project/json-value';
import { useProjectStore } from '../project/project-store';
import { nativeLocalizationTarget } from '../commands/native-command-execution';
import { fixturePatchAck } from './patch-ack-fixture';

/** Records and Speech Sidecars each have a file of their own. */
const ownsRecordFile = (root: string | undefined) =>
  root === 'speech' || isAuthoringCollectionKey(root);

const defaultSession = '11111111-1111-4111-8111-111111111111';

/** Hold the first native acknowledgment at the IPC boundary while allowing
 * later requests through after it settles. Delayed-input UI tests share this
 * fixture instead of each installing a subtly different interception. */
export function holdFirstNativeProjectPatch() {
  const actualPatch = window.noveltea.nativeProjectPatch;
  let first = true;
  let releaseFirst: (() => Promise<void>) | null = null;
  Object.defineProperty(window.noveltea, 'nativeProjectPatch', {
    configurable: true,
    value: vi.fn((...args: Parameters<typeof actualPatch>) => {
      if (!first) return actualPatch(...args);
      first = false;
      return new Promise<Awaited<ReturnType<typeof actualPatch>>>((resolve, reject) => {
        releaseFirst = async () => {
          await Promise.resolve(actualPatch(...args)).then(resolve, reject);
        };
      });
    }),
  });
  return {
    isHeld: () => releaseFirst !== null,
    release: async () => {
      if (!releaseFirst) throw new Error('No native patch is awaiting acknowledgment.');
      await releaseFirst();
    },
  };
}

/** This is a controlled fake *native acknowledgment*, not a TS Workspace
 * writer. Tests of view-level asynchronous commands can exercise the actual
 * proposal/acknowledgment boundary, while real worker/CLI certification
 * verifies native mutation semantics and source generation. */
export function admitNativeRendererCommandFixture(
  project: AuthoringProject,
  session = defaultSession,
  fixtureOptions: { includeSavedOwners?: boolean } = {},
) {
  let revision = 0;
  let document: JsonValue = toJsonValue(project);
  const savedDocument = toJsonValue(project);
  const admitted = useProjectStore.getState().loadProjectDocument({
    document,
    savedDocument: document,
    nativeSession: true,
    projectPath: '/mock/project',
    projectFilePath: '/mock/project/project.yaml',
    projectSessionId: session,
  });
  if (!admitted) throw new Error('Test Project was not admitted.');
  useCommandStore.getState().enableNativeCommandMode(revision);

  const acknowledgments = (paths: readonly string[]) => {
    const owners = new Set<string>(['project', 'editor', 'traits', 'typography']);
    const records: Record<string, { source: JsonValue }> = {};
    for (const owner of ['editor', 'traits', 'typography']) {
      if (hasJsonAtPointer(document, `/${owner}`))
        records[owner] = { source: getJsonAtPointer(document, `/${owner}`) };
    }
    for (const collection of authoringCollectionKeys) {
      const entries = (document as Record<string, unknown>)[collection];
      if (!entries || typeof entries !== 'object' || Array.isArray(entries)) continue;
      for (const id of Object.keys(entries)) {
        const owner = `${collection}/${id}`;
        owners.add(owner);
        records[owner] = { source: getJsonAtPointer(document, `/${owner}`) };
      }
    }
    for (const path of paths) {
      const segments = parseJsonPointer(path);
      const collection = segments[0];
      const owner =
        collection === 'localization'
          ? (nativeLocalizationTarget(path)?.owner ?? 'project')
          : ownsRecordFile(collection) && segments.length > 1
            ? `${collection}/${segments[1]}`
            : collection === 'traits' || collection === 'editor' || collection === 'typography'
              ? collection
              : 'project';
      owners.add(owner);
      if (owner === 'project') continue;
      const recordPointer = owner.startsWith('i18n/')
        ? (() => {
            const parts = owner.split('/');
            if (parts[1] === 'locales')
              return `/localization/translations/${parts[2]!.slice(0, -5)}`;
            if (parts[1] === 'assets') return `/localization/assets/${parts[2]!.slice(0, -5)}`;
            if (parts[1] === 'tracking.yaml') return '/localization/sourceMessageTracking';
            if (parts[1] === 'orphans.yaml') return '/localization/orphanedMessages';
            if (parts[1] === 'usage-notes.yaml') return '/localization/usageNotes';
            if (parts[1] === 'messages.yaml') return '/localization';
            return '/localization';
          })()
        : `/${owner}`;
      if (hasJsonAtPointer(document, recordPointer))
        records[owner] = { source: getJsonAtPointer(document, recordPointer) };
    }
    return {
      accepted: true,
      error: '',
      snapshot: {
        workingRevision: revision,
        diskSourceRevision: `sha256:${'0'.repeat(64)}`,
        source: document,
        normalized: document,
        dirty: true,
        valid: true,
        diagnostics: [],
        inventory: [],
        recordSnapshots: records,
      },
      affectedRecords: [...owners],
      diagnosticsAdded: [],
      diagnosticsRemoved: [],
    };
  };

  let lastPatchedPaths: string[] = [];
  const patch = vi.fn(async (id: string, expected: number, patches: JsonPatchOperation[]) => {
    if (id !== session || expected !== revision)
      throw new Error('Native fixture received a stale Project revision.');
    document = applyJsonPatch(document, patches).document;
    lastPatchedPaths = patches.map((item) => item.path);
    revision++;
    const result = acknowledgments(lastPatchedPaths);
    const owners = [
      ...new Set(
        lastPatchedPaths.map((path) => {
          const segments = parseJsonPointer(path);
          const collection = segments[0];
          return collection === 'localization'
            ? (nativeLocalizationTarget(path)?.owner ?? 'project')
            : ownsRecordFile(collection) && segments.length > 1
              ? `${collection}/${segments[1]}`
              : collection === 'traits' || collection === 'editor' || collection === 'typography'
                ? collection
                : 'project';
        }),
      ),
    ];
    return fixturePatchAck(
      {
        ...result,
        affectedRecords: owners,
        snapshot: {
          ...result.snapshot,
          dirtyPatches: [],
        },
      },
      expected,
    );
  });
  const save = vi.fn(
    async (
      id: string,
      expected: number,
      _saveUnits?: string | string[],
      options?: { structuralPathsByOwner?: Record<string, string[]> },
    ) => {
      if (id !== session || expected !== revision)
        throw new Error('Native fixture received a stale Save revision.');
      revision++;
      // Ordinary renderer tests omit physical owner data to isolate scoped
      // Save projection. Opt-in reconciliation tests must exercise the real
      // native response shape, which reports committed physical owners even
      // when there was no external disk change.
      const acknowledgement = acknowledgments(
        options?.structuralPathsByOwner ? lastPatchedPaths : ['/project'],
      );
      if (options?.structuralPathsByOwner) return acknowledgement;
      if (fixtureOptions.includeSavedOwners) {
        return {
          ...acknowledgement,
          affectedRecords: ['project'],
          snapshot: { ...acknowledgement.snapshot, baseline: document },
        };
      }
      return { ...acknowledgement, affectedRecords: [] };
    },
  );
  Object.defineProperty(window.noveltea, 'nativeProjectPatch', {
    configurable: true,
    value: patch,
  });
  Object.defineProperty(window.noveltea, 'nativeProjectSaveUnit', {
    configurable: true,
    value: save,
  });
  const useDisk = vi.fn(async (id: string, expected: number, saveUnitId: string) => {
    if (id !== session || expected !== revision)
      throw new Error('Native fixture received a stale Use Disk revision.');
    const match = /^record:([^:]+):(.+)$/.exec(saveUnitId);
    if (!match) throw new Error('Native fixture requires a record Save unit.');
    const owner = `${match[1]}/${match[2]}`;
    const pointer = `/${owner}`;
    const original = getJsonAtPointer(savedDocument, pointer);
    document = applyJsonPatch(document, [
      { op: 'replace', path: pointer, value: original },
    ]).document;
    revision++;
    const acknowledgement = acknowledgments([pointer]);
    return {
      ...acknowledgement,
      affectedRecords: [owner],
      snapshot: {
        ...acknowledgement.snapshot,
        recordSnapshots: {
          [owner]: {
            source: original,
            normalized: original,
            baseline: original,
            diskSourceRevision: `sha256:${'0'.repeat(64)}`,
            dirty: false,
          },
        },
      },
    };
  });
  Object.defineProperty(window.noveltea, 'nativeProjectUseDiskUnit', {
    configurable: true,
    value: useDisk,
  });
  return { patch, save, useDisk, workingRevision: () => revision };
}
