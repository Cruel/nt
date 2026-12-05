import type { ToolDiagnostic, ToolSeverity } from '../../shared/editor-tooling';

const severityRank: Record<ToolSeverity, number> = {
  info: 0,
  warning: 1,
  error: 2,
};

function decodePointerSegment(segment: string) {
  return segment.replaceAll('~1', '/').replaceAll('~0', '~');
}

function diagnosticOwnerPaths(diagnostic: ToolDiagnostic): readonly string[] {
  return diagnostic.ownerPaths && diagnostic.ownerPaths.length > 0
    ? diagnostic.ownerPaths
    : [diagnostic.path];
}

type DiagnosticCounts = Readonly<{ warning: number; error: number }>;
interface DiagnosticIndex {
  records: Map<string, Map<string, ToolSeverity>>;
  collections: Map<string, DiagnosticCounts>;
}

const emptyCounts: DiagnosticCounts = Object.freeze({ warning: 0, error: 0 });
// Workspace diagnostics are immutable publications. Unrelated store updates
// must not rescan every diagnostic for every mounted record.
const indexes = new WeakMap<readonly ToolDiagnostic[], DiagnosticIndex>();

function diagnosticIndex(diagnostics: readonly ToolDiagnostic[]): DiagnosticIndex {
  const cached = indexes.get(diagnostics);
  if (cached) return cached;
  const index: DiagnosticIndex = { records: new Map(), collections: new Map() };
  for (const diagnostic of diagnostics) {
    const collections = new Set<string>();
    for (const path of diagnosticOwnerPaths(diagnostic)) {
      const [, rawCollection, rawEntityId] = path.split('/');
      const collection = decodePointerSegment(rawCollection ?? '');
      const entityId = decodePointerSegment(rawEntityId ?? '');
      if (!collection) continue;
      collections.add(collection);
      if (!entityId) continue;
      let records = index.records.get(collection);
      if (!records) index.records.set(collection, (records = new Map()));
      const previous = records.get(entityId);
      if (previous === undefined || severityRank[diagnostic.severity] > severityRank[previous])
        records.set(entityId, diagnostic.severity);
    }
    // Multiple owners in one collection still count as one diagnostic.
    for (const collection of collections) {
      const previous = index.collections.get(collection) ?? emptyCounts;
      index.collections.set(collection, {
        warning: previous.warning + Number(diagnostic.severity === 'warning'),
        error: previous.error + Number(diagnostic.severity === 'error'),
      });
    }
  }
  indexes.set(diagnostics, index);
  return index;
}

export function diagnosticSeverityForRecord(
  diagnostics: readonly ToolDiagnostic[],
  collection: string | undefined,
  entityId: string | undefined,
): ToolSeverity | null {
  if (!collection || !entityId) return null;
  return diagnosticIndex(diagnostics).records.get(collection)?.get(entityId) ?? null;
}

export function diagnosticCountsForCollection(
  diagnostics: readonly ToolDiagnostic[],
  collection: string | undefined,
) {
  return collection
    ? (diagnosticIndex(diagnostics).collections.get(collection) ?? emptyCounts)
    : emptyCounts;
}
