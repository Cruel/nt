import type {
  NativeSemanticGraph,
  NativeSemanticGraphDelta,
} from '../../main/services/native-authoring-worker-contract';
import type {
  AuthoringDependencyEdge,
  AuthoringDependencyGraph,
  AuthoringDependencyGraphSnapshot,
  AuthoringDependencyNode,
  AuthoringDependencyNodeKey,
  AuthoringDependencyRole,
  DependencyImpactFacet,
} from '../../shared/authoring-dependency-contracts';
import { AUTHORING_DEPENDENCY_ROLES } from '../../shared/authoring-dependency-contracts';
import {
  authoringCollectionKeys,
  type AuthoringCollectionKey,
} from '../../shared/project-schema/authoring-collections';
import { serializeAuthoringDependencyNodeKey } from '../../shared/authoring-graph-queries';
import {
  admitNativeGraph,
  applyNativeGraphDelta,
  graphData,
  occurrenceIdentity,
  type NativeGraphOccurrence,
} from './native-authoring-graph-delta';
import { ResidentGraphMap } from './resident-graph-map';

export type NativeRendererGraphSnapshot = AuthoringDependencyGraphSnapshot & {
  readonly nativeGraph: NativeSemanticGraph;
};

const roles = new Set<string>(AUTHORING_DEPENDENCY_ROLES);
const facets = new Set<string>([
  'reference-integrity',
  'tooling-reference',
  'preview-visual',
  'preview-ui',
  'resource',
  'validation',
  'runtime-only',
]);

function key(input: NativeSemanticGraph['nodes'][number]['key']): AuthoringDependencyNodeKey {
  if (input.kind === 'record')
    return { ...input, collection: input.collection as AuthoringCollectionKey };
  if (input.kind === 'nested')
    return {
      ...input,
      ownerCollection: input.ownerCollection as AuthoringCollectionKey,
      family: input.family as Extract<AuthoringDependencyNodeKey, { kind: 'nested' }>['family'],
    };
  return input;
}

function appendIndex(index: Map<string, string[]>, key: string, value: string) {
  const entries = index.get(key);
  if (entries) entries.push(value);
  else index.set(key, [value]);
}

function assertAdmissible(
  nativeGraph: NativeSemanticGraph,
  options: { readOnlyScopedPreview?: boolean } = {},
) {
  const complete = nativeGraph.complete && nativeGraph.incompleteOwners.length === 0;
  // Preview can use trustworthy graph edges despite an unrelated invalid Record.
  // Project/localization/physical-source uncertainty is not safely attributable,
  // so it continues to block even read-only preview. Mutation callers never opt in.
  const scopedIncomplete =
    !nativeGraph.complete &&
    nativeGraph.incompleteOwners.length > 0 &&
    nativeGraph.incompleteOwners.every((owner) => {
      const separator = owner.indexOf('/');
      return (
        separator > 0 &&
        separator === owner.lastIndexOf('/') &&
        owner.length > separator + 1 &&
        authoringCollectionKeys.includes(owner.slice(0, separator) as AuthoringCollectionKey)
      );
    });
  if (
    !graphData(nativeGraph).sourceRevisions.get('project.yaml') ||
    (!complete && (!options.readOnlyScopedPreview || !scopedIncomplete))
  )
    throw new Error('Native semantic graph is incomplete; unsafe editor actions are blocked.');
}

function projectNode(node: NativeSemanticGraph['nodes'][number]): AuthoringDependencyNode {
  const resolved = key(node.key);
  return Object.freeze({
    key: Object.freeze(resolved),
    keyText: serializeAuthoringDependencyNodeKey(resolved),
    owningPath: node.owningPath,
    label: node.label,
  });
}

function projectEdge(
  edge: NativeSemanticGraph['edges'][number],
): AuthoringDependencyEdge | undefined {
  if (!roles.has(edge.role) || edge.facets.some((facet) => !facets.has(facet)))
    throw new Error(
      `Native graph contains unsupported edge semantics: role=${edge.role}; facets=${edge.facets.join(',')}`,
    );
  // One physical reference can have an aggregate dependency edge as well
  // as one or more occurrence records. Find Usages presents the precise
  // occurrences once; retain the aggregate only in the native DTO for
  // dependency/preview impact calculations.
  if (edge.role === 'source-recognized-reference' || edge.role === 'lua-recognized-reference')
    return undefined;
  return Object.freeze({
    ...edge,
    source: Object.freeze(key(edge.source)),
    target: Object.freeze(key(edge.target)),
    role: edge.role as AuthoringDependencyRole,
    facets: edge.facets as DependencyImpactFacet[],
  });
}

function projectOccurrence(
  occurrence: NativeGraphOccurrence,
  id: string,
  nodes: ReadonlyMap<string, AuthoringDependencyNode>,
  ownerKey: string | undefined,
): AuthoringDependencyEdge | undefined {
  const owner = ownerKey === undefined ? undefined : nodes.get(ownerKey);
  if (!owner) return undefined;
  const target = key(occurrence.target);
  const role =
    occurrence.classification === 'possible-lexical'
      ? 'lua-possible-reference'
      : 'source-recognized-reference';
  return Object.freeze({
    id,
    source: owner.key,
    target: Object.freeze(target),
    sourcePath: occurrence.ownerPath,
    targetPath:
      nodes.get(serializeAuthoringDependencyNodeKey(target))?.owningPath ?? occurrence.ownerPath,
    role,
    facets: Object.freeze(['tooling-reference'] as const),
    targetImpactPaths: Object.freeze([]),
    repair: Object.freeze({ kind: 'blocked', reason: 'Source references require author review.' }),
    evidence: Object.freeze([
      Object.freeze({
        kind: 'source-occurrence',
        sourceUrl: occurrence.sourceUrl,
        classification: occurrence.classification,
        line: occurrence.line,
        column: occurrence.column,
        endLine: occurrence.line,
        endColumn: occurrence.column + occurrence.value.length,
        ...(occurrence.rewriteRange ? { rewriteRange: occurrence.rewriteRange } : {}),
      }),
    ]),
  } satisfies AuthoringDependencyEdge);
}

type SetIndex = ResidentGraphMap<ResidentGraphMap<true>>;
function residentIndex(map: Map<string, string[]>): SetIndex {
  return ResidentGraphMap.from(
    [...map].map(
      ([id, values]) =>
        [
          id,
          ResidentGraphMap.from(new Map(values.map((value) => [value, true] as const))),
        ] as const,
    ),
  );
}
function changeIndex(index: SetIndex, key: string, id: string, add: boolean): SetIndex {
  const prior = index.get(key) ?? ResidentGraphMap.empty<true>();
  const next = add ? prior.with(id, true) : prior.without(id);
  return next.size ? index.with(key, next) : index.without(key);
}
const adjacencyValues = new WeakMap<ResidentGraphMap<true>, readonly string[]>();
function adjacencyArray(ids: ResidentGraphMap<true>): readonly string[] {
  let value = adjacencyValues.get(ids);
  if (!value) {
    value = Object.freeze([...ids.keys()]);
    adjacencyValues.set(ids, value);
  }
  return value;
}
class AdjacencyView implements ReadonlyMap<string, readonly string[]> {
  #ordered?: Map<string, readonly string[]>;
  constructor(private readonly index: SetIndex) {
    Object.freeze(this);
  }
  get size() {
    return this.index.size;
  }
  get(key: string) {
    const ids = this.index.get(key);
    return ids ? adjacencyArray(ids) : undefined;
  }
  has(key: string) {
    return this.index.has(key);
  }
  private ordered() {
    return (this.#ordered ??= new Map(
      [...this.index].map(([key, ids]) => [key, adjacencyArray(ids)]),
    ));
  }
  entries() {
    return this.ordered().entries();
  }
  keys() {
    return this.index.keys();
  }
  values() {
    return this.ordered().values();
  }
  [Symbol.iterator]() {
    return this.entries();
  }
  forEach(
    callback: (
      value: readonly string[],
      key: string,
      map: ReadonlyMap<string, readonly string[]>,
    ) => void,
    thisArg?: unknown,
  ) {
    for (const [key, value] of this) callback.call(thisArg, value, key, this);
  }
}
const adjacencyViews = new WeakMap<SetIndex, AdjacencyView>();
function adjacency(index: SetIndex) {
  let view = adjacencyViews.get(index);
  if (!view) {
    view = new AdjacencyView(index);
    adjacencyViews.set(index, view);
  }
  return view;
}
interface ProjectionIndex {
  nodes: ResidentGraphMap<AuthoringDependencyNode>;
  edges: ResidentGraphMap<AuthoringDependencyEdge>;
  incoming: SetIndex;
  outgoing: SetIndex;
  owned: SetIndex;
  occurrencesByOwner: SetIndex;
  occurrencesByTarget: SetIndex;
}
const projections = new WeakMap<AuthoringDependencyGraph, ProjectionIndex>();
function publish(
  index: ProjectionIndex,
  nativeGraph: NativeSemanticGraph,
  projectInstanceId: string,
  projectRevision: number,
): NativeRendererGraphSnapshot {
  const graph: AuthoringDependencyGraph = Object.freeze({
    nodesByKey: index.nodes,
    edgesById: index.edges,
    incomingEdgeIdsByNodeKey: adjacency(index.incoming),
    outgoingEdgeIdsByNodeKey: adjacency(index.outgoing),
    sourceNodeKeysByOwnedPath: adjacency(index.owned),
    get diagnostics() {
      return nativeGraph.diagnostics;
    },
  });
  projections.set(graph, index);
  return Object.freeze({
    projectInstanceId,
    projectRevision,
    graphRevision: nativeGraph.generation,
    graph,
    nativeGraph,
  });
}

function occurrenceEdgeId(identity: string, ordinal: number) {
  return `native-source-occurrence:${identity}:${ordinal}`;
}
function occurrenceTarget(item: NativeGraphOccurrence) {
  return serializeAuthoringDependencyNodeKey(key(item.target));
}

/** Full projection builds lookup tables and adjacency lists in one pass. */
export function projectNativeGraphForRenderer(
  nativeGraph: NativeSemanticGraph,
  projectInstanceId: string,
  projectRevision: number,
  options: { readOnlyScopedPreview?: boolean } = {},
): NativeRendererGraphSnapshot {
  assertAdmissible(nativeGraph, options);
  const nodes = new Map<string, AuthoringDependencyNode>();
  const edges = new Map<string, AuthoringDependencyEdge>();
  const incoming = new Map<string, string[]>();
  const outgoing = new Map<string, string[]>();
  const owned = new Map<string, string[]>();
  const primaryOwner = new Map<string, string>();
  const occurrencesByOwner = new Map<string, string[]>();
  const occurrencesByTarget = new Map<string, string[]>();
  for (const raw of nativeGraph.nodes) {
    const node = projectNode(raw);
    nodes.set(node.keyText, node);
    appendIndex(owned, node.owningPath, node.keyText);
    const primary = primaryOwner.get(node.owningPath);
    if (primary === undefined || node.keyText < primary)
      primaryOwner.set(node.owningPath, node.keyText);
  }
  const insert = (edge: AuthoringDependencyEdge | undefined) => {
    if (!edge) return;
    edges.set(edge.id, edge);
    appendIndex(outgoing, serializeAuthoringDependencyNodeKey(edge.source), edge.id);
    appendIndex(incoming, serializeAuthoringDependencyNodeKey(edge.target), edge.id);
  };
  for (const raw of nativeGraph.edges) insert(projectEdge(raw));
  const counts = new Map<string, number>();
  for (const occurrence of nativeGraph.occurrences) {
    const id = occurrenceIdentity(occurrence);
    const count = counts.get(id) ?? 0;
    counts.set(id, count + 1);
    if (!count) {
      appendIndex(occurrencesByOwner, occurrence.ownerPath, id);
      appendIndex(occurrencesByTarget, occurrenceTarget(occurrence), id);
    }
    insert(
      projectOccurrence(
        occurrence,
        occurrenceEdgeId(id, count),
        nodes,
        primaryOwner.get(occurrence.ownerPath),
      ),
    );
  }
  return publish(
    {
      nodes: ResidentGraphMap.from(nodes),
      edges: ResidentGraphMap.from(edges),
      incoming: residentIndex(incoming),
      outgoing: residentIndex(outgoing),
      owned: residentIndex(owned),
      occurrencesByOwner: residentIndex(occurrencesByOwner),
      occurrencesByTarget: residentIndex(occurrencesByTarget),
    },
    admitNativeGraph(nativeGraph),
    projectInstanceId,
    projectRevision,
  );
}

/** Apply only the changed native evidence and the occurrence projections
 * whose owner/target node identity changed. No old snapshot is mutated. */
export function projectNativeGraphDelta(
  previous: NativeRendererGraphSnapshot,
  delta: NativeSemanticGraphDelta,
  projectRevision: number,
  options: { readOnlyScopedPreview?: boolean } = {},
): NativeRendererGraphSnapshot {
  const nativeGraph = applyNativeGraphDelta(previous.nativeGraph, delta);
  assertAdmissible(nativeGraph, options);
  const prior = projections.get(previous.graph);
  if (!prior) throw new Error('Native graph delta lacks a projected base.');
  const next = { ...prior };
  const oldData = graphData(previous.nativeGraph);
  const newData = graphData(nativeGraph);
  const affected = new Set<string>();
  const reproject = new Set<string>();
  const nodeChanges = new Map<
    string,
    { before?: AuthoringDependencyNode; after?: AuthoringDependencyNode }
  >();
  for (const raw of delta.nodes.removed) {
    const node = projectNode(raw);
    nodeChanges.set(node.keyText, { before: prior.nodes.get(node.keyText) });
  }
  for (const raw of delta.nodes.added) {
    const node = projectNode(raw);
    nodeChanges.set(node.keyText, { ...nodeChanges.get(node.keyText), after: node });
  }
  const collect = (index: SetIndex, id: string) => {
    for (const occurrence of index.get(id)?.unorderedKeys() ?? []) {
      affected.add(occurrence);
      reproject.add(occurrence);
    }
  };
  for (const [id, { before, after }] of nodeChanges) {
    if (before?.owningPath !== after?.owningPath) {
      if (before) {
        collect(prior.occurrencesByOwner, before.owningPath);
        next.owned = changeIndex(next.owned, before.owningPath, id, false);
      }
      if (after) {
        collect(prior.occurrencesByOwner, after.owningPath);
        next.owned = changeIndex(next.owned, after.owningPath, id, true);
      }
      collect(prior.occurrencesByTarget, id);
    }
    next.nodes = after ? next.nodes.with(id, after) : next.nodes.without(id);
  }
  const remove = (id: string) => {
    const edge = next.edges.get(id);
    if (!edge) return;
    next.edges = next.edges.without(id);
    next.incoming = changeIndex(
      next.incoming,
      serializeAuthoringDependencyNodeKey(edge.target),
      id,
      false,
    );
    next.outgoing = changeIndex(
      next.outgoing,
      serializeAuthoringDependencyNodeKey(edge.source),
      id,
      false,
    );
  };
  const insert = (edge: AuthoringDependencyEdge | undefined) => {
    if (!edge) return;
    next.edges = next.edges.with(edge.id, edge);
    next.incoming = changeIndex(
      next.incoming,
      serializeAuthoringDependencyNodeKey(edge.target),
      edge.id,
      true,
    );
    next.outgoing = changeIndex(
      next.outgoing,
      serializeAuthoringDependencyNodeKey(edge.source),
      edge.id,
      true,
    );
  };
  for (const raw of delta.edges.removed) remove(raw.id);
  for (const raw of delta.edges.added) insert(projectEdge(raw));
  for (const item of delta.occurrences.removed) affected.add(occurrenceIdentity(item));
  for (const item of delta.occurrences.added) affected.add(occurrenceIdentity(item));
  for (const id of affected) {
    const before = oldData.occurrences.get(id);
    const after = newData.occurrences.get(id);
    const retained = reproject.has(id) ? 0 : Math.min(before?.count ?? 0, after?.count ?? 0);
    if (before) {
      for (let i = retained; i < before.count; i++) remove(occurrenceEdgeId(id, i));
      if (!after) {
        next.occurrencesByOwner = changeIndex(
          next.occurrencesByOwner,
          before.value.ownerPath,
          id,
          false,
        );
        next.occurrencesByTarget = changeIndex(
          next.occurrencesByTarget,
          occurrenceTarget(before.value),
          id,
          false,
        );
      }
    }
    if (after) {
      if (!before) {
        next.occurrencesByOwner = changeIndex(
          next.occurrencesByOwner,
          after.value.ownerPath,
          id,
          true,
        );
        next.occurrencesByTarget = changeIndex(
          next.occurrencesByTarget,
          occurrenceTarget(after.value),
          id,
          true,
        );
      }
      const owner = next.owned.get(after.value.ownerPath)?.firstKey();
      for (let i = retained; i < after.count; i++)
        insert(projectOccurrence(after.value, occurrenceEdgeId(id, i), next.nodes, owner));
    }
  }
  return publish(next, nativeGraph, previous.projectInstanceId, projectRevision);
}
