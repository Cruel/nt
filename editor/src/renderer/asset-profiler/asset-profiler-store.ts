import { create } from 'zustand';
import type {
  AssetProfilerWirePayload,
  AssetProfilerWireEntry,
  AssetProfilerWireChange,
} from '../../shared/asset-profiler-protocol';
import type { EnginePreviewAssetMemoryTarget } from '../../shared/preview-protocol';

type AssetProfilerDecimalField =
  | 'sessionId'
  | 'latestSequence'
  | 'capturedAtNs'
  | 'inventoryRevision'
  | 'earliestRetainedSequence'
  | 'lostChangeCount'
  | 'afterSequence'
  | 'sequence'
  | 'timestampNs'
  | 'sourceBytes'
  | 'preparedCpuBytes'
  | 'gpuBytes'
  | 'audioBytes'
  | 'temporaryBytes'
  | 'warmPreparedCpuBytes'
  | 'warmGpuBytes'
  | 'warmAudioBytes'
  | 'assetRamBytes'
  | 'ordinaryTextureBytes'
  | 'renderTargetBytes'
  | 'totalGpuResourceBytes'
  | 'inUse'
  | 'prefetched'
  | 'cached'
  | 'loading'
  | 'finishing'
  | 'blocked'
  | 'failed'
  | 'accountingRevision'
  | 'rendererSampledAtNs'
  | 'readyBeforeUse'
  | 'loadedTooLate'
  | 'notPrefetched'
  | 'blockedByMemoryLimit'
  | 'prefetchedButUnused'
  | 'reloadedAfterRemoval'
  | 'assetWaitCount'
  | 'assetWaitTimeNs'
  | 'sourceGeneration'
  | 'loadingMemoryBytes'
  | 'jobId'
  | 'prefetchGeneration'
  | 'reloadCount'
  | 'generation'
  | 'presentationRevision'
  | 'expectedNextCount'
  | 'possibleNextCount'
  | 'executionDistance'
  | 'executionOrder'
  | 'dependencyPriority'
  | 'usedCount'
  | 'lateCount'
  | 'unusedCount'
  | 'operationId'
  | 'startedAtNs'
  | 'durationNs'
  | 'requestId'
  | 'compressedBytes'
  | 'uncompressedBytes';

const DECIMAL_KEYS = new Set<AssetProfilerDecimalField>([
  'sessionId',
  'latestSequence',
  'capturedAtNs',
  'inventoryRevision',
  'earliestRetainedSequence',
  'lostChangeCount',
  'afterSequence',
  'sequence',
  'timestampNs',
  'sourceBytes',
  'preparedCpuBytes',
  'gpuBytes',
  'audioBytes',
  'temporaryBytes',
  'warmPreparedCpuBytes',
  'warmGpuBytes',
  'warmAudioBytes',
  'assetRamBytes',
  'ordinaryTextureBytes',
  'renderTargetBytes',
  'totalGpuResourceBytes',
  'inUse',
  'prefetched',
  'cached',
  'loading',
  'finishing',
  'failed',
  'accountingRevision',
  'rendererSampledAtNs',
  'readyBeforeUse',
  'loadedTooLate',
  'notPrefetched',
  'blockedByMemoryLimit',
  'prefetchedButUnused',
  'reloadedAfterRemoval',
  'assetWaitCount',
  'assetWaitTimeNs',
  'sourceGeneration',
  'loadingMemoryBytes',
  'jobId',
  'prefetchGeneration',
  'reloadCount',
  'generation',
  'presentationRevision',
  'expectedNextCount',
  'possibleNextCount',
  'executionDistance',
  'executionOrder',
  'dependencyPriority',
  'usedCount',
  'lateCount',
  'unusedCount',
  'operationId',
  'startedAtNs',
  'durationNs',
  'requestId',
  'compressedBytes',
  'uncompressedBytes',
]);

export function normalizeAssetProfilerValue(value: unknown, key?: string): unknown {
  if (value === null || value === undefined) return value;
  if (typeof value === 'string' && key && DECIMAL_KEYS.has(key as AssetProfilerDecimalField))
    return BigInt(value);
  if (Array.isArray(value)) return value.map((item) => normalizeAssetProfilerValue(item));
  if (typeof value === 'object') {
    return Object.fromEntries(
      Object.entries(value).map(([childKey, child]) => [
        childKey,
        normalizeAssetProfilerValue(child, childKey),
      ]),
    );
  }
  return value;
}

type NormalizeDecimal<T> = T extends string ? bigint : T;
type NormalizeAssetProfiler<T, Key extends PropertyKey = never> = [Key] extends [never]
  ? T extends readonly (infer Item)[]
    ? NormalizeAssetProfiler<Item>[]
    : T extends object
      ? { [Property in keyof T]: NormalizeAssetProfiler<T[Property], Property> }
      : T
  : Key extends AssetProfilerDecimalField
    ? NormalizeDecimal<T>
    : T extends readonly (infer Item)[]
      ? NormalizeAssetProfiler<Item>[]
      : T extends object
        ? { [Property in keyof T]: NormalizeAssetProfiler<T[Property], Property> }
        : T;

export type NormalizedAssetProfilerPayload = NormalizeAssetProfiler<AssetProfilerWirePayload>;
export type NormalizedAssetProfilerEntry = NormalizeAssetProfiler<AssetProfilerWireEntry>;
export type NormalizedAssetProfilerChange = NormalizeAssetProfiler<AssetProfilerWireChange>;

function normalizePayload(payload: AssetProfilerWirePayload) {
  return normalizeAssetProfilerValue(payload) as NormalizedAssetProfilerPayload;
}

// Match the native bounded-history policy for accumulated deltas as well. Weight only
// prediction detail, whose dynamic size can dwarf ordinary telemetry events.
const PREDICTION_HISTORY_BUDGET = 4 * 1024 * 1024;
const detailWeights = new WeakMap<NormalizedAssetProfilerChange, number>();

function detailWeight(value: unknown): number {
  if (typeof value === 'string') return 32 + value.length * 2;
  if (Array.isArray(value)) return value.reduce((sum, item) => sum + detailWeight(item), 32);
  if (typeof value === 'object' && value !== null) {
    return Object.entries(value).reduce(
      (sum, [key, item]) => sum + key.length * 2 + detailWeight(item),
      64,
    );
  }
  return 16;
}

function boundedHistory(changes: NormalizedAssetProfilerChange[]) {
  let bytes = 0;
  let start = changes.length;
  for (; start > Math.max(0, changes.length - 8192); --start) {
    const change = changes[start - 1]!;
    if (change.kind !== 'prefetch-generation-upsert') continue;
    let weight = detailWeights.get(change);
    if (weight === undefined) {
      weight = detailWeight(change.generation);
      detailWeights.set(change, weight);
    }
    if (bytes > 0 && bytes + weight > PREDICTION_HISTORY_BUDGET) break;
    bytes += weight;
  }
  return changes.slice(start);
}

export function assetProfilerEntryKey(entry: NormalizedAssetProfilerEntry) {
  return `${entry.assetType}\0${entry.cacheKey.stableIdentity}\0${entry.cacheKey.sourceGeneration}`;
}

function inventoryByKey(entries: NormalizedAssetProfilerEntry[]) {
  return new Map(entries.map((entry) => [assetProfilerEntryKey(entry), entry]));
}

export type AssetProfilerStatus = 'disconnected' | 'unsupported' | 'loading' | 'ready' | 'error';

export type AssetProfilerViewId = 'overview' | 'prediction' | 'issues' | 'assets';
export type AssetProfilerApplyResult =
  | 'accepted'
  | 'history-gap'
  | 'session-mismatch'
  | 'cursor-mismatch'
  | 'stale';

interface AssetProfilerLocalState {
  selectedView: AssetProfilerViewId;
  issueQuery: string;
  issueType: string;
  assetQuery: string;
  assetState: string;
  assetType: string;
  assetSort: string;
  expandedIssueIds: string[];
  expandedAssetIds: string[];
}

const defaultLocalState = (): AssetProfilerLocalState => ({
  selectedView: 'overview',
  issueQuery: '',
  issueType: 'all',
  assetQuery: '',
  assetState: 'all',
  assetType: 'all',
  assetSort: 'default',
  expandedIssueIds: [],
  expandedAssetIds: [],
});

export interface AssetProfilerStore extends AssetProfilerLocalState {
  status: AssetProfilerStatus;
  payload: NormalizedAssetProfilerPayload | null;
  lastAcceptedSessionId: bigint | null;
  assetsByKey: ReadonlyMap<string, NormalizedAssetProfilerEntry>;
  changes: NormalizedAssetProfilerChange[];
  historyGapNotice: boolean;
  error: string | null;
  simulationPolicy: { target: EnginePreviewAssetMemoryTarget; label: string } | null;
  setStatus: (status: AssetProfilerStatus, error?: string | null) => void;
  setSimulationPolicy: (
    policy: { target: EnginePreviewAssetMemoryTarget; label: string } | null,
  ) => void;
  setSelectedView: (view: AssetProfilerViewId) => void;
  setIssueQuery: (query: string) => void;
  setIssueType: (type: string) => void;
  toggleExpandedIssue: (id: string) => void;
  setAssetQuery: (query: string) => void;
  setAssetState: (state: string) => void;
  setAssetType: (type: string) => void;
  setAssetSort: (sort: string) => void;
  toggleExpandedAsset: (id: string) => void;
  applyPayload: (payload: AssetProfilerWirePayload) => AssetProfilerApplyResult;
  clear: (status?: AssetProfilerStatus) => void;
  resetForEditorReload: () => void;
}

export const useAssetProfilerStore = create<AssetProfilerStore>()((set) => ({
  ...defaultLocalState(),
  status: 'disconnected',
  payload: null,
  lastAcceptedSessionId: null,
  assetsByKey: new Map(),
  changes: [],
  historyGapNotice: false,
  error: null,
  simulationPolicy: null,
  setStatus: (status, error = null) => set({ status, error }),
  setSimulationPolicy: (simulationPolicy) => set({ simulationPolicy }),
  setSelectedView: (selectedView) => set({ selectedView }),
  setIssueQuery: (issueQuery) => set({ issueQuery }),
  setIssueType: (issueType) => set({ issueType }),
  toggleExpandedIssue: (id) =>
    set((current) => ({
      expandedIssueIds: current.expandedIssueIds.includes(id)
        ? current.expandedIssueIds.filter((candidate) => candidate !== id)
        : [...current.expandedIssueIds, id],
    })),
  setAssetQuery: (assetQuery) => set({ assetQuery }),
  setAssetState: (assetState) => set({ assetState }),
  setAssetType: (assetType) => set({ assetType }),
  setAssetSort: (assetSort) => set({ assetSort }),
  toggleExpandedAsset: (id) =>
    set((current) => ({
      expandedAssetIds: current.expandedAssetIds.includes(id)
        ? current.expandedAssetIds.filter((candidate) => candidate !== id)
        : [...current.expandedAssetIds, id],
    })),
  clear: (status = 'disconnected') =>
    set({
      status,
      payload: null,
      assetsByKey: new Map(),
      changes: [],
      historyGapNotice: false,
      error: null,
    }),
  resetForEditorReload: () =>
    set((current) => ({
      ...defaultLocalState(),
      status: 'disconnected',
      payload: null,
      lastAcceptedSessionId: null,
      assetsByKey: new Map(),
      changes: [],
      historyGapNotice: false,
      error: null,
      simulationPolicy: current.simulationPolicy,
    })),
  applyPayload: (wirePayload) => {
    const payload = normalizePayload(wirePayload);
    let result: AssetProfilerApplyResult = 'accepted';
    set((current) => {
      if (payload.kind === 'delta') {
        if (!current.payload || payload.sessionId !== current.payload.sessionId) {
          result = 'session-mismatch';
          return current;
        }
        if (payload.afterSequence !== current.payload.latestSequence) {
          result =
            payload.afterSequence < current.payload.latestSequence ? 'stale' : 'cursor-mismatch';
          return current;
        }
      }
      if (payload.kind === 'full') {
        const changes = boundedHistory(payload.retainedChanges);
        const replacementSession =
          current.lastAcceptedSessionId !== null &&
          payload.sessionId !== current.lastAcceptedSessionId;
        return {
          ...(replacementSession ? defaultLocalState() : current),
          simulationPolicy: current.simulationPolicy,
          status: 'ready',
          payload,
          lastAcceptedSessionId: payload.sessionId,
          assetsByKey: inventoryByKey(payload.assets),
          changes,
          historyGapNotice:
            changes.length < payload.retainedChanges.length ||
            !payload.historyComplete ||
            (!replacementSession && current.historyGapNotice),
          error: null,
        };
      }
      if (payload.historyGap) {
        result = 'history-gap';
        return {
          ...current,
          status: 'ready',
          payload,
          lastAcceptedSessionId: payload.sessionId,
          assetsByKey: payload.replacementInventory
            ? inventoryByKey(payload.replacementInventory)
            : current.assetsByKey,
          changes: boundedHistory(payload.changes),
          historyGapNotice: true,
          error: null,
        };
      }
      const combined = [...current.changes, ...payload.changes];
      const changes = boundedHistory(combined);
      return {
        ...current,
        status: 'ready',
        payload,
        lastAcceptedSessionId: payload.sessionId,
        assetsByKey: payload.replacementInventory
          ? inventoryByKey(payload.replacementInventory)
          : current.assetsByKey,
        changes,
        historyGapNotice: current.historyGapNotice || changes.length < combined.length,
        error: null,
      };
    });
    return result;
  },
}));
