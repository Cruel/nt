import { describe, expect, it } from 'vite-plus/test';
import type {
  NativeSemanticGraph,
  NativeSemanticGraphDelta,
} from '../../main/services/native-authoring-worker-contract';
import {
  nativeGraphChangedSourceOwnerPaths,
  nativeGraphImpactedOwnerPaths,
} from '../../main/services/native-semantic-graph-queries';
import {
  projectNativeGraphDelta,
  projectNativeGraphForRenderer,
  type NativeRendererGraphSnapshot,
} from '../project/native-authoring-graph-projection';
import { stampNativeGraph } from '../project/native-authoring-graph-delta';
import {
  semanticUsagesForTarget,
  preflightGraphCommand,
} from '../project/authoring-graph-consumers';
import { generateAuthoringRepairPlan } from '../project/authoring-repair';
import type { AuthoringCollectionKey } from '../../shared/project-schema/authoring-collections';

const node = (collection: AuthoringCollectionKey, id: string, label = id) => {
  const key = { kind: 'record' as const, collection, id };
  return { key, keyText: JSON.stringify(key), owningPath: `/${collection}/${id}`, label };
};
const room = node('rooms', 'foyer');
const asset = node('assets', 'backdrop');
const other = node('assets', 'other');
const script = node('scripts', 'story');
const edge: NativeSemanticGraph['edges'][number] = {
  id: 'room-background',
  source: room.key,
  target: asset.key,
  sourcePath: '/rooms/foyer/data/background/asset',
  targetPath: asset.owningPath,
  role: 'room-background',
  facets: ['reference-integrity', 'tooling-reference', 'preview-visual'],
  targetImpactPaths: ['/assets/backdrop/data/source/path'],
  repair: { kind: 'set-null', path: '/rooms/foyer/data/background/asset' },
};
const occurrence: NativeSemanticGraph['occurrences'][number] = {
  ownerPath: script.owningPath,
  sourceUrl: 'project:/scripts/story.lua',
  sourceRevision: 'v1',
  line: 8,
  column: 5,
  value: 'backdrop',
  classification: 'exact-manual',
  target: asset.key,
};
const diagnostic: NativeSemanticGraph['diagnostics'][number] = {
  severity: 'warning',
  code: 'test.source',
  path: script.owningPath,
  message: 'Review source',
};
function full(overrides: Partial<NativeSemanticGraph> = {}): NativeSemanticGraph {
  return {
    mode: 'full',
    projectSessionId: 'session',
    generation: 1,
    graphGeneration: 1,
    workingRevision: 0,
    complete: true,
    incompleteOwners: [],
    nodes: [room, asset, other, script],
    edges: [edge],
    occurrences: [occurrence, occurrence],
    diagnostics: [diagnostic, diagnostic],
    sourceRevisions: { 'project.yaml': 'v1' },
    textSourceRevisions: { 'scripts/story.lua': 'v1' },
    sourceOwners: { 'scripts/story.lua': [script.owningPath] },
    ...overrides,
  };
}
function delta(
  base: NativeSemanticGraph,
  changes: Partial<NativeSemanticGraphDelta> = {},
): NativeSemanticGraphDelta {
  return {
    mode: 'delta',
    projectSessionId: base.projectSessionId,
    generation: base.generation,
    baseGraphGeneration: base.graphGeneration,
    graphGeneration: base.graphGeneration + 1,
    workingRevision: base.workingRevision + 1,
    complete: true,
    incompleteOwners: [],
    nodes: { removed: [], added: [] },
    edges: { removed: [], added: [] },
    occurrences: { removed: [], added: [] },
    diagnostics: { removed: [], added: [] },
    sourceRevisions: { removed: [], upserted: {} },
    textSourceRevisions: { removed: [], upserted: {} },
    sourceOwners: { removed: [], upserted: {} },
    ...changes,
  };
}
function snapshot(graph: NativeSemanticGraph, revision = 0) {
  return projectNativeGraphForRenderer(graph, 'instance', revision, {
    readOnlyScopedPreview: true,
  });
}
function contents(value: NativeRendererGraphSnapshot) {
  const g = value.graph;
  return {
    nodes: [...g.nodesByKey],
    edges: [...g.edgesById],
    incoming: [...g.incomingEdgeIdsByNodeKey],
    outgoing: [...g.outgoingEdgeIdsByNodeKey],
    owned: [...g.sourceNodeKeysByOwnedPath],
    diagnostics: g.diagnostics,
    native: value.nativeGraph,
  };
}
function equivalent(
  before: NativeRendererGraphSnapshot,
  change: NativeSemanticGraphDelta,
  expected: NativeSemanticGraph,
) {
  const next = projectNativeGraphDelta(before, change, before.projectRevision + 1, {
    readOnlyScopedPreview: true,
  });
  const rebuilt = snapshot(expected, next.projectRevision);
  expect(contents(next)).toEqual(contents(rebuilt));
  for (const target of [asset.key, other.key]) {
    expect(semanticUsagesForTarget(next, target)).toEqual(semanticUsagesForTarget(rebuilt, target));
    const input = {
      projectInstanceId: 'instance',
      projectRevision: next.projectRevision,
      target,
      operation: 'delete' as const,
    };
    expect(preflightGraphCommand({ ...input, snapshot: next })).toEqual(
      preflightGraphCommand({ ...input, snapshot: rebuilt }),
    );
    expect(
      generateAuthoringRepairPlan({
        ...input,
        snapshot: next,
        deletePath: `/${target.collection}/${target.id}`,
      }),
    ).toEqual(
      generateAuthoringRepairPlan({
        ...input,
        snapshot: rebuilt,
        deletePath: `/${target.collection}/${target.id}`,
      }),
    );
  }
  expect(
    nativeGraphImpactedOwnerPaths(
      next.nativeGraph,
      ['/assets/backdrop/data/source/path'],
      'preview-visual',
    ),
  ).toEqual(
    nativeGraphImpactedOwnerPaths(
      rebuilt.nativeGraph,
      ['/assets/backdrop/data/source/path'],
      'preview-visual',
    ),
  );
  return next;
}

describe('incremental native renderer projection', () => {
  it.skipIf(!process.env.NOVELTEA_RENDERER_GRAPH_BENCHMARK)(
    'reports full projection, revision stamp and bounded delta publication at 500 and 5000 nodes',
    () => {
      const summary = (samples: number[]) => {
        samples.sort((a, b) => a - b);
        return {
          p50: samples[Math.ceil(samples.length * 0.5) - 1]!,
          p95: samples[Math.ceil(samples.length * 0.95) - 1]!,
        };
      };
      for (const count of [500, 5000]) {
        const extra = Array.from({ length: count - 4 }, (_, i) => node('assets', `asset-${i}`));
        const occurrences = Array.from({ length: count }, (_, i) => ({
          ...occurrence,
          line: i + 1,
        }));
        const fixture = full({ nodes: [room, asset, other, script, ...extra], occurrences });
        const fullTimes: number[] = [];
        let current = snapshot(structuredClone(fixture));
        for (let i = 0; i < 7; i++) {
          const input = structuredClone(fixture);
          const started = performance.now();
          current = snapshot(input);
          const duration = performance.now() - started;
          if (i >= 2) fullTimes.push(duration);
        }
        const stampTimes: number[] = [];
        const deltaTimes: number[] = [];
        let original = occurrences[0]!;
        for (let i = 0; i < 105; i++) {
          const changed = { ...original, sourceRevision: `v${i + 2}` };
          const update = delta(current.nativeGraph, {
            occurrences: { removed: [original], added: [changed] },
          });
          let started = performance.now();
          current = projectNativeGraphDelta(current, update, i + 1);
          const deltaDuration = performance.now() - started;
          started = performance.now();
          const stamped = stampNativeGraph(
            current.nativeGraph,
            current.nativeGraph.workingRevision,
          );
          const stampDuration = performance.now() - started;
          expect(stamped.graphGeneration).toBe(update.graphGeneration);
          expect(current.graph.edgesById.size).toBe(count + 1);
          if (i >= 5) {
            deltaTimes.push(deltaDuration);
            stampTimes.push(stampDuration);
          }
          original = changed;
        }
        console.info(
          JSON.stringify({
            nodes: count,
            occurrences: count,
            fullMs: summary(fullTimes),
            deltaMs: summary(deltaTimes),
            stampMs: summary(stampTimes),
          }),
        );
      }
    },
    30000,
  );
  it('shares unaffected indexes and old evidence across label, reference, text and diagnostic deltas', () => {
    const base = full();
    const before = snapshot(base);
    const renamed = { ...asset, label: 'New backdrop' };
    const rename = delta(base, { nodes: { removed: [asset], added: [renamed] } });
    const expected1 = full({
      graphGeneration: 2,
      workingRevision: 1,
      nodes: [room, renamed, other, script],
    });
    const after = equivalent(before, rename, expected1);
    expect(after.graph.edgesById).toBe(before.graph.edgesById);
    expect(after.graph.incomingEdgeIdsByNodeKey).toBe(before.graph.incomingEdgeIdsByNodeKey);
    expect(after.graph.sourceNodeKeysByOwnedPath).toBe(before.graph.sourceNodeKeysByOwnedPath);
    expect(after.nativeGraph.edges).toBe(before.nativeGraph.edges);
    expect(before.nativeGraph.nodes.find((n) => n.keyText === asset.keyText)?.label).toBe(
      'backdrop',
    );

    const replacement = {
      ...edge,
      id: 'new-background',
      target: other.key,
      targetPath: other.owningPath,
      targetImpactPaths: ['/assets/other/data/source/path'],
    };
    const text = { ...occurrence, sourceRevision: 'v2', target: other.key, value: 'other' };
    const edit = delta(after.nativeGraph, {
      edges: { removed: [edge], added: [replacement] },
      occurrences: { removed: [occurrence, occurrence], added: [text] },
      diagnostics: { removed: [diagnostic], added: [] },
      textSourceRevisions: { removed: [], upserted: { 'scripts/story.lua': 'v2' } },
    });
    const expected2 = full({
      ...expected1,
      graphGeneration: 3,
      workingRevision: 2,
      edges: [replacement],
      occurrences: [text],
      diagnostics: [diagnostic],
      textSourceRevisions: { 'scripts/story.lua': 'v2' },
    });
    const changed = equivalent(after, edit, expected2);
    expect(changed.graph.nodesByKey).toBe(after.graph.nodesByKey);
    expect(after.nativeGraph.occurrences).toHaveLength(2);
    expect(nativeGraphChangedSourceOwnerPaths(after.nativeGraph, changed.nativeGraph)).toEqual([
      script.owningPath,
    ]);
    const stamped = stampNativeGraph(changed.nativeGraph, 3);
    expect(stamped.workingRevision).toBe(3);
    expect(stamped.occurrences).toBe(changed.nativeGraph.occurrences);
  });
  it('reprojects retained occurrences when missing owners/targets arrive or disappear, preserving multiplicity', () => {
    const base = full({ nodes: [room, other], edges: [] });
    const before = snapshot(base);
    expect(before.graph.edgesById.size).toBe(0);
    const added = equivalent(
      before,
      delta(base, { nodes: { removed: [], added: [script, asset] } }),
      full({ graphGeneration: 2, workingRevision: 1, edges: [] }),
    );
    expect(semanticUsagesForTarget(added, asset.key)).toHaveLength(2);
    const removed = equivalent(
      added,
      delta(added.nativeGraph, {
        nodes: { removed: [asset], added: [] },
        occurrences: { removed: [occurrence], added: [] },
        complete: false,
        incompleteOwners: ['assets/backdrop'],
      }),
      full({
        graphGeneration: 3,
        workingRevision: 2,
        nodes: [room, other, script],
        edges: [],
        occurrences: [occurrence],
        complete: false,
        incompleteOwners: ['assets/backdrop'],
      }),
    );
    expect(semanticUsagesForTarget(removed, asset.key)).toHaveLength(1);
    expect(semanticUsagesForTarget(added, asset.key)).toHaveLength(2);
  });
  it('fails closed on invalid bases, unknown removals and global incomplete evidence', () => {
    const base = full();
    const before = snapshot(base);
    expect(() =>
      projectNativeGraphDelta(before, delta(base, { baseGraphGeneration: 99 }), 1),
    ).toThrow('resident');
    expect(() =>
      projectNativeGraphDelta(
        before,
        delta(base, { nodes: { removed: [node('rooms', 'missing')], added: [] } }),
        1,
      ),
    ).toThrow('unknown');
    expect(() =>
      projectNativeGraphDelta(
        before,
        delta(base, {
          complete: false,
          incompleteOwners: ['i18n/messages.yaml'],
        }),
        1,
        { readOnlyScopedPreview: true },
      ),
    ).toThrow('incomplete');
    expect(before.graph.edgesById.size).toBe(3);
  });
  it('retains unrelated node, edge and adjacency identity across a large graph delta', () => {
    const nodes = Array.from({ length: 5000 }, (_, i) => node('assets', `asset-${i}`));
    const base = full({ nodes: [room, asset, script, ...nodes], occurrences: [], diagnostics: [] });
    const prior = snapshot(base);
    const stableNode = prior.graph.nodesByKey.get(
      JSON.stringify(['record', 'assets', 'asset-4999']),
    );
    const change = delta(base, {
      nodes: { removed: [nodes[0]!], added: [{ ...nodes[0]!, label: 'Edited' }] },
    });
    const after = projectNativeGraphDelta(prior, change, 1);
    expect(after.graph.nodesByKey.size).toBe(prior.graph.nodesByKey.size);
    expect(after.graph.nodesByKey.get(JSON.stringify(['record', 'assets', 'asset-4999']))).toBe(
      stableNode,
    );
    expect(after.graph.edgesById).toBe(prior.graph.edgesById);
    expect(after.graph.incomingEdgeIdsByNodeKey).toBe(prior.graph.incomingEdgeIdsByNodeKey);
    expect(after.graph.sourceNodeKeysByOwnedPath).toBe(prior.graph.sourceNodeKeysByOwnedPath);
  });
});
