import type {
  NativeSemanticGraph,
  NativeSemanticGraphDelta,
} from '../../main/services/native-authoring-worker-contract';

function compare(left: string, right: string): number {
  return left < right ? -1 : left > right ? 1 : 0;
}

function applyArrayDelta<T>(
  previous: T[],
  delta: { removed: T[]; added: T[] },
  order: (item: T) => string,
): T[] {
  if (!delta.removed.length && !delta.added.length) return previous;
  const removals = new Map<string, number>();
  for (const item of delta.removed) {
    const key = JSON.stringify(item);
    removals.set(key, (removals.get(key) ?? 0) + 1);
  }
  const remaining = previous.filter((item) => {
    const key = JSON.stringify(item);
    const count = removals.get(key);
    if (!count) return true;
    if (count === 1) removals.delete(key);
    else removals.set(key, count - 1);
    return false;
  });
  if (removals.size) throw new Error('Native graph delta removed unknown evidence.');
  return [...remaining, ...delta.added].sort(
    (left, right) =>
      compare(order(left), order(right)) || compare(JSON.stringify(left), JSON.stringify(right)),
  );
}

function applyMapDelta<T>(
  previous: Record<string, T>,
  delta: { removed: string[]; upserted: Record<string, T> },
): Record<string, T> {
  if (!delta.removed.length && !Object.keys(delta.upserted).length) return previous;
  const next = { ...previous };
  for (const key of delta.removed) {
    if (!Object.hasOwn(next, key)) throw new Error('Native graph delta removed unknown source.');
    delete next[key];
  }
  return { ...next, ...delta.upserted };
}

/** Apply native exact-value multiset changes; never infer relationships from
 * renderer Project content. The canonical native order is retained for queries. */
export function applyNativeGraphDelta(
  previous: NativeSemanticGraph,
  delta: NativeSemanticGraphDelta,
): NativeSemanticGraph {
  if (
    previous.projectSessionId !== delta.projectSessionId ||
    previous.generation !== delta.generation ||
    previous.graphGeneration !== delta.baseGraphGeneration ||
    delta.graphGeneration !== delta.baseGraphGeneration + 1 ||
    delta.workingRevision < previous.workingRevision
  )
    throw new Error('Native graph delta does not match the resident graph.');
  return {
    mode: 'full',
    projectSessionId: delta.projectSessionId,
    generation: delta.generation,
    workingRevision: delta.workingRevision,
    graphGeneration: delta.graphGeneration,
    complete: delta.complete,
    incompleteOwners: delta.incompleteOwners,
    nodes: applyArrayDelta(previous.nodes, delta.nodes, (item) => item.keyText),
    edges: applyArrayDelta(previous.edges, delta.edges, (item) => item.id),
    occurrences: applyArrayDelta(previous.occurrences, delta.occurrences, (item) =>
      [
        item.sourceUrl,
        item.ownerPath,
        JSON.stringify(item.target),
        item.line,
        item.column,
        item.classification,
      ].join('|'),
    ),
    diagnostics: applyArrayDelta(previous.diagnostics, delta.diagnostics, (item) =>
      [item.path, item.code, item.message].join('|'),
    ),
    sourceRevisions: applyMapDelta(previous.sourceRevisions, delta.sourceRevisions),
    textSourceRevisions: applyMapDelta(previous.textSourceRevisions, delta.textSourceRevisions),
    sourceOwners: applyMapDelta(previous.sourceOwners, delta.sourceOwners),
  };
}
