import type {
  NativeSemanticGraph,
  NativeSemanticGraphDelta,
} from '../../main/services/native-authoring-worker-contract';
import { ResidentGraphMap } from './resident-graph-map';

type Node = NativeSemanticGraph['nodes'][number];
type Edge = NativeSemanticGraph['edges'][number];
export type NativeGraphOccurrence = NativeSemanticGraph['occurrences'][number];
type Diagnostic = NativeSemanticGraph['diagnostics'][number];
type Counted<T> = { value: T; count: number };

export function occurrenceIdentity(item: NativeGraphOccurrence): string {
  // Include the native ordering fields and all evidence, not its array offset.
  return [
    item.sourceUrl,
    item.ownerPath,
    JSON.stringify(item.target),
    item.line,
    item.column,
    item.classification,
    JSON.stringify(item),
  ].join('|');
}
function diagnosticIdentity(item: Diagnostic): string {
  return [item.path, item.code, item.message, JSON.stringify(item)].join('|');
}

function freeze<T>(value: T): T {
  if (value && typeof value === 'object' && !Object.isFrozen(value)) {
    for (const child of Object.values(value)) freeze(child);
    Object.freeze(value);
  }
  return value;
}

function indexed<T>(items: T[], key: (item: T) => string): ResidentGraphMap<T> {
  const entries = new Map<string, T>();
  for (const item of items) {
    const id = key(item);
    if (entries.has(id)) throw new Error('Native graph contains duplicate identity.');
    entries.set(id, freeze(item));
  }
  return ResidentGraphMap.from(entries);
}

function counted<T>(items: T[], key: (item: T) => string): ResidentGraphMap<Counted<T>> {
  const entries = new Map<string, Counted<T>>();
  for (const item of items) {
    const id = key(item);
    const existing = entries.get(id);
    if (existing) existing.count++;
    else entries.set(id, { value: freeze(item), count: 1 });
  }
  return ResidentGraphMap.from(entries);
}

function updateIndexed<T>(
  before: ResidentGraphMap<T>,
  delta: { removed: T[]; added: T[] },
  key: (item: T) => string,
): ResidentGraphMap<T> {
  let next = before;
  for (const item of delta.removed) {
    const id = key(item);
    const existing = next.get(id);
    if (!existing || JSON.stringify(existing) !== JSON.stringify(item))
      throw new Error('Native graph delta removed unknown evidence.');
    next = next.without(id);
  }
  for (const item of delta.added) {
    const id = key(item);
    if (next.has(id)) throw new Error('Native graph delta added duplicate identity.');
    next = next.with(id, freeze(item));
  }
  return next;
}

function updateCounted<T>(
  before: ResidentGraphMap<Counted<T>>,
  delta: { removed: T[]; added: T[] },
  key: (item: T) => string,
): ResidentGraphMap<Counted<T>> {
  let next = before;
  for (const item of delta.removed) {
    const id = key(item);
    const existing = next.get(id);
    if (!existing) throw new Error('Native graph delta removed unknown evidence.');
    next =
      existing.count === 1
        ? next.without(id)
        : next.with(id, { value: existing.value, count: existing.count - 1 });
  }
  for (const item of delta.added) {
    const id = key(item);
    const existing = next.get(id);
    next = next.with(id, {
      value: existing?.value ?? freeze(item),
      count: (existing?.count ?? 0) + 1,
    });
  }
  return next;
}

function updateSources<T>(
  before: ResidentGraphMap<T>,
  delta: { removed: string[]; upserted: Record<string, T> },
): ResidentGraphMap<T> {
  let next = before;
  for (const path of delta.removed) {
    if (!next.has(path)) throw new Error('Native graph delta removed unknown source.');
    next = next.without(path);
  }
  for (const [path, value] of Object.entries(delta.upserted)) next = next.with(path, freeze(value));
  return next;
}

interface NativeGraphData {
  nodes: ResidentGraphMap<Node>;
  edges: ResidentGraphMap<Edge>;
  occurrences: ResidentGraphMap<Counted<NativeGraphOccurrence>>;
  diagnostics: ResidentGraphMap<Counted<Diagnostic>>;
  sourceRevisions: ResidentGraphMap<string>;
  textSourceRevisions: ResidentGraphMap<string>;
  sourceOwners: ResidentGraphMap<string[]>;
}

const residentData = new WeakMap<NativeSemanticGraph, NativeGraphData>();
export function graphData(graph: NativeSemanticGraph): NativeGraphData {
  let data = residentData.get(graph);
  if (!data) {
    data = {
      nodes: indexed(graph.nodes, (item) => item.keyText),
      edges: indexed(graph.edges, (item) => item.id),
      occurrences: counted(graph.occurrences, occurrenceIdentity),
      diagnostics: counted(graph.diagnostics, diagnosticIdentity),
      sourceRevisions: ResidentGraphMap.from(Object.entries(graph.sourceRevisions)),
      textSourceRevisions: ResidentGraphMap.from(Object.entries(graph.textSourceRevisions)),
      sourceOwners: ResidentGraphMap.from(
        Object.entries(graph.sourceOwners ?? {}).map(
          ([path, owners]) => [path, freeze(owners)] as const,
        ),
      ),
    };
    residentData.set(graph, data);
  }
  return data;
}

const materialized = new WeakMap<object, unknown>();
function memo<T>(key: object, build: () => T): T {
  if (!materialized.has(key)) materialized.set(key, freeze(build()));
  return materialized.get(key) as T;
}
function values<T>(index: ResidentGraphMap<T>): T[] {
  return memo(index, () => [...index.values()]);
}
function occurrences<T>(index: ResidentGraphMap<Counted<T>>): T[] {
  return memo(index, () => {
    const result: T[] = [];
    for (const { value, count } of index.values())
      for (let i = 0; i < count; i++) result.push(value);
    return result;
  });
}
function sources<T>(index: ResidentGraphMap<T>): Record<string, T> {
  return memo(index, () => Object.fromEntries(index));
}

type GraphHeader = Pick<
  NativeSemanticGraph,
  | 'projectSessionId'
  | 'generation'
  | 'workingRevision'
  | 'graphGeneration'
  | 'complete'
  | 'incompleteOwners'
>;

function view(header: GraphHeader, data: NativeGraphData): NativeSemanticGraph {
  const graph: NativeSemanticGraph = Object.freeze({
    mode: 'full',
    projectSessionId: header.projectSessionId,
    generation: header.generation,
    workingRevision: header.workingRevision,
    graphGeneration: header.graphGeneration,
    complete: header.complete,
    incompleteOwners: freeze(header.incompleteOwners),
    get nodes() {
      return values(data.nodes);
    },
    get edges() {
      return values(data.edges);
    },
    get occurrences() {
      return occurrences(data.occurrences);
    },
    get diagnostics() {
      return occurrences(data.diagnostics);
    },
    get sourceRevisions() {
      return sources(data.sourceRevisions);
    },
    get textSourceRevisions() {
      return sources(data.textSourceRevisions);
    },
    get sourceOwners() {
      return sources(data.sourceOwners);
    },
  });
  residentData.set(graph, data);
  return graph;
}

export function admitNativeGraph(graph: NativeSemanticGraph): NativeSemanticGraph {
  return view(graph, graphData(graph));
}

export function stampNativeGraph(
  graph: NativeSemanticGraph,
  workingRevision: number,
): NativeSemanticGraph {
  return view(
    {
      projectSessionId: graph.projectSessionId,
      generation: graph.generation,
      graphGeneration: graph.graphGeneration,
      workingRevision,
      complete: graph.complete,
      incompleteOwners: graph.incompleteOwners,
    },
    graphData(graph),
  );
}

/** Native exact-value multiset changes touch only resident index paths. A
 * full array/record view is materialized lazily by consumers that request it. */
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
  const data = graphData(previous);
  return view(delta, {
    nodes: updateIndexed(data.nodes, delta.nodes, (item) => item.keyText),
    edges: updateIndexed(data.edges, delta.edges, (item) => item.id),
    occurrences: updateCounted(data.occurrences, delta.occurrences, occurrenceIdentity),
    diagnostics: updateCounted(data.diagnostics, delta.diagnostics, diagnosticIdentity),
    sourceRevisions: updateSources(data.sourceRevisions, delta.sourceRevisions),
    textSourceRevisions: updateSources(data.textSourceRevisions, delta.textSourceRevisions),
    sourceOwners: updateSources(data.sourceOwners, delta.sourceOwners),
  });
}
