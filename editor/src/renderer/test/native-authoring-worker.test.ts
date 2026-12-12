import { EventEmitter } from 'node:events';
import { cp, copyFile, mkdtemp, mkdir, readFile, rm, writeFile } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { describe, expect, it } from 'vite-plus/test';
import { parseDocument } from 'yaml';
import { NativeAuthoringSessionBridge } from '../../main/services/native-authoring-session-bridge';
import { NativeAuthoringWorkingProject } from '../../main/services/native-authoring-working-project';
import { createInitialCommandBusState, executeCommand } from '../commands/command-bus';
import type { JsonValue } from '../project/json-value';
import { fixturePatchAck } from '../test-support/patch-ack-fixture';
import {
  projectNativeGraphDelta,
  projectNativeGraphForRenderer,
  type NativeRendererGraphSnapshot,
} from '../project/native-authoring-graph-projection';
import { stampNativeGraph } from '../project/native-authoring-graph-delta';

const initial = {
  workingRevision: 0,
  diskSourceRevision: 'sha256:' + '0'.repeat(64),
  source: { schema: 'noveltea.project.workspace' },
  normalized: { schema: 'noveltea.project.workspace' },
  dirtyPatches: [],
  dirty: false,
  valid: true,
  diagnostics: [],
  inventory: ['project.yaml'],
};
const observation = {
  authoritative: true,
  scopedAuthority: true,
  unchanged: false,
  fullRescan: false,
  error: '',
  added: [],
  changed: ['records/rooms/foyer.yaml'],
  removed: [],
  revisions: { 'records/rooms/foyer.yaml': 'sha256:' + '1'.repeat(64) },
  watchPaths: [],
  invalidSources: [],
  recordDiagnostics: [],
};

class FakeWorker extends EventEmitter {
  readonly sent: unknown[] = [];
  terminated = false;
  postMessage(message: unknown) {
    this.sent.push(message);
    if (
      typeof message === 'object' &&
      message !== null &&
      'type' in message &&
      message.type === 'shutdown'
    ) {
      this.terminated = true;
      queueMicrotask(() => this.emit('exit', 0));
    }
  }
  terminate() {
    this.terminated = true;
    return Promise.resolve(0);
  }
}

describe('native worker session bridge (main-owned authority)', () => {
  it.each([
    'wrong-base',
    'skipped-revision',
    'extra-owner',
    'legacy-shape',
    'missing-diagnostics-proof',
  ])('fails closed on invalid PatchAck continuity: %s', async (failure) => {
    const worker = new FakeWorker();
    const bridge = new NativeAuthoringSessionBridge(
      { requireActiveProjectRoot: () => '/trusted/project', isCurrent: () => true },
      { addonPath: '/trusted/addon.node', createWorker: () => worker },
    );
    const opening = bridge.open('A');
    worker.emit('message', {
      type: 'snapshot',
      sessionId: 'A',
      generation: 1,
      sequence: 0,
      snapshot: initial,
    });
    await opening;
    const requested = bridge.request({
      operation: 'patch',
      expectedRevision: 0,
      patches: [{ operation: 'replace', path: '/project/name', value: 'Changed' }],
    });
    const lifecycle = {
      accepted: true,
      error: '',
      affectedRecords: ['project'],
      snapshot: { ...initial, workingRevision: 1, dirty: true },
      diagnosticsAdded: [],
      diagnosticsRemoved: [],
    };
    const ack = fixturePatchAck(lifecycle, 0);
    const invalid =
      failure === 'wrong-base'
        ? { ...ack, baseWorkingRevision: 3 }
        : failure === 'skipped-revision'
          ? { ...ack, workingRevision: 2 }
          : failure === 'extra-owner'
            ? { ...ack, affectedSnapshots: { ...ack.affectedSnapshots, 'rooms/untouched': null } }
            : failure === 'missing-diagnostics-proof'
              ? { ...ack, projectDiagnostics: null }
              : lifecycle;
    worker.emit('message', {
      type: 'response',
      sessionId: 'A',
      generation: 1,
      requestId: 1,
      result: invalid,
    });
    await expect(requested).rejects.toThrow(/PatchAck/);
    expect(worker.terminated).toBe(true);
    await bridge.closeAndWait();
  });

  it('allows an ordinary command response to overtake detached validation', async () => {
    const worker = new FakeWorker();
    const bridge = new NativeAuthoringSessionBridge(
      { requireActiveProjectRoot: () => '/trusted/project', isCurrent: () => true },
      { addonPath: '/trusted/addon.node', createWorker: () => worker },
    );
    const opening = bridge.open('A');
    const envelope = { sessionId: 'A', generation: 1 };
    worker.emit('message', { ...envelope, type: 'snapshot', sequence: 0, snapshot: initial });
    await opening;
    const validation = bridge.request({ operation: 'validateWorking', expectedRevision: 0 });
    const rejected = expect(validation).rejects.toThrow('obsolete validation');
    const observed = bridge.request({ operation: 'observe' });
    worker.emit('message', { ...envelope, type: 'response', requestId: 2, result: observation });
    await expect(observed).resolves.toMatchObject(observation);
    worker.emit('message', {
      ...envelope,
      type: 'requestFailure',
      requestId: 1,
      code: 'editor.native-validation.source-conflict',
      error: 'obsolete validation',
    });
    await rejected;
    expect(worker.terminated).toBe(false);
    await bridge.closeAndWait();
  });

  it('requests cooperative shutdown and waits for worker exit before cleanup', async () => {
    const worker = new FakeWorker();
    let forced = false;
    worker.terminate = () => {
      forced = true;
      return Promise.resolve(0);
    };
    worker.postMessage = (message) => {
      worker.sent.push(message);
    };
    const bridge = new NativeAuthoringSessionBridge(
      { requireActiveProjectRoot: () => '/trusted/project', isCurrent: () => true },
      { addonPath: '/trusted/addon.node', createWorker: () => worker },
    );
    const opening = bridge.open('A');
    worker.emit('message', {
      type: 'snapshot',
      sessionId: 'A',
      generation: 1,
      sequence: 0,
      snapshot: initial,
    });
    await opening;
    bridge.close();
    let completed = false;
    const cleanup = bridge.closeAndWait().then(() => {
      completed = true;
    });
    await Promise.resolve();
    expect(completed).toBe(false);
    expect(worker.sent.at(-1)).toEqual({ type: 'shutdown' });
    expect(forced).toBe(false);
    worker.emit('exit', 0);
    await cleanup;
    expect(completed).toBe(true);
    expect(forced).toBe(false);
  });

  it('rejects a graph DTO with an inner Project identity differing from the response envelope', async () => {
    const worker = new FakeWorker();
    const bridge = new NativeAuthoringSessionBridge(
      {
        requireActiveProjectRoot: () => '/trusted/project',
        isCurrent: () => true,
      },
      {
        addonPath: '/trusted/addon.node',
        createWorker: () => worker,
      },
    );
    const opening = bridge.open('current-graph');
    worker.emit('message', {
      type: 'snapshot',
      sessionId: 'current-graph',
      generation: 1,
      sequence: 0,
      snapshot: initial,
    });
    await opening;
    const result = bridge.request({ operation: 'semanticGraph', expectedRevision: 0 });
    worker.emit('message', {
      type: 'response',
      sessionId: 'current-graph',
      generation: 1,
      requestId: 1,
      result: {
        projectSessionId: 'different-project',
        generation: 1,
        workingRevision: 0,
        sourceRevisions: { 'project.yaml': 'sha256:' + '1'.repeat(64) },
        mode: 'full',
        graphGeneration: 1,
        textSourceRevisions: {},
        complete: true,
        incompleteOwners: [],
        nodes: [],
        edges: [],
        occurrences: [],
        diagnostics: [],
      },
    });
    await expect(result).rejects.toThrow('semantic graph identity mismatch');
    expect(worker.terminated).toBe(true);
  });

  it('admits only current Project roots and drops old-worker events after switching', async () => {
    let active = 'A';
    const workers: FakeWorker[] = [];
    const notifications: string[] = [];
    const bridge = new NativeAuthoringSessionBridge(
      {
        requireActiveProjectRoot: (id) => {
          if (id !== active) throw new Error('stale');
          return '/trusted/project';
        },
        isCurrent: (id) => id === active,
      },
      {
        addonPath: '/trusted/addon.node',
        createWorker: (_file, options) => {
          expect(options.workerData.root).toBe('/trusted/project');
          const worker = new FakeWorker();
          workers.push(worker);
          return worker;
        },
      },
    );
    bridge.subscribe((event) => notifications.push(event.changedRecords.join(',')));
    await expect(bridge.open('stale')).rejects.toThrow('stale');
    expect(workers).toHaveLength(0);
    const first = bridge.open('A');
    workers[0]!.emit('message', {
      type: 'snapshot',
      sessionId: 'A',
      generation: 1,
      sequence: 0,
      snapshot: initial,
    });
    await expect(first).resolves.toMatchObject({ sessionId: 'A', snapshot: initial });
    workers[0]!.emit('message', {
      type: 'delta',
      sessionId: 'A',
      generation: 1,
      sequence: 1,
      observation,
      changedRecords: ['rooms/foyer'],
      changedSourcePaths: observation.changed,
    });
    expect(notifications).toEqual(['rooms/foyer']);
    active = 'B';
    const second = bridge.open('B');
    expect(workers[0]!.terminated).toBe(true);
    workers[0]!.emit('message', {
      type: 'delta',
      sessionId: 'A',
      generation: 1,
      sequence: 2,
      observation,
      changedRecords: ['rooms/old'],
      changedSourcePaths: observation.changed,
    });
    const nextGeneration = 3;
    workers[1]!.emit('message', {
      type: 'snapshot',
      sessionId: 'B',
      generation: nextGeneration,
      sequence: 0,
      snapshot: initial,
    });
    await expect(second).resolves.toMatchObject({ sessionId: 'B' });
    expect(notifications).toEqual(['rooms/foyer']);
    bridge.close();
  });

  it('serializes request IDs, rejects invalid sequences, and restarts after worker failure', async () => {
    const workers: FakeWorker[] = [];
    const bridge = new NativeAuthoringSessionBridge(
      {
        requireActiveProjectRoot: () => '/trusted/project',
        isCurrent: () => true,
      },
      {
        addonPath: '/trusted/addon.node',
        createWorker: () => {
          const worker = new FakeWorker();
          workers.push(worker);
          return worker;
        },
      },
    );
    const failures: string[] = [];
    bridge.onFailure((error) => failures.push(error.message));
    const opened = bridge.open('A');
    workers[0]!.emit('message', {
      type: 'snapshot',
      sessionId: 'A',
      generation: 1,
      sequence: 0,
      snapshot: initial,
    });
    await opened;
    const requested = bridge.request({ operation: 'observe' });
    expect(workers[0]!.sent).toEqual([{ operation: 'observe', requestId: 1 }]);
    workers[0]!.emit('message', {
      type: 'response',
      sessionId: 'A',
      generation: 1,
      requestId: 1,
      result: observation,
    });
    await expect(requested).resolves.toMatchObject(observation);
    const cleanValidation = bridge.request({ operation: 'validateClean' });
    expect(workers[0]!.sent.at(-1)).toEqual({ operation: 'validateClean', requestId: 2 });
    workers[0]!.emit('message', {
      type: 'response',
      sessionId: 'A',
      generation: 1,
      requestId: 2,
      result: {
        valid: false,
        cacheHit: true,
        diagnostics: [
          {
            code: 'source.yaml',
            path: '/rooms/foyer',
            severity: 'error',
            message: 'Bad YAML',
            sourcePath: 'records/rooms/foyer.yaml',
            line: 2,
            column: 3,
          },
        ],
        work: {
          recheckedRecords: 0,
          retainedRecords: 0,
          recheckedContributions: 0,
          retainedContributions: 0,
        },
      },
    });
    await expect(cleanValidation).resolves.toMatchObject({
      cacheHit: true,
      diagnostics: [{ line: 2, column: 3 }],
    });
    const complete = bridge.request({
      operation: 'prepareCompleteWorking',
      expectedRevision: 0,
      testId: '',
      editorProjection: false,
    });
    expect(workers[0]!.sent.at(-1)).toEqual({
      operation: 'prepareCompleteWorking',
      expectedRevision: 0,
      testId: '',
      editorProjection: false,
      requestId: 3,
    });
    workers[0]!.emit('message', {
      type: 'response',
      sessionId: 'A',
      generation: 1,
      requestId: 3,
      result: {
        accepted: true,
        error: '',
        workingRevision: 0,
        project: { schema: 'noveltea.authoring.project' },
        recordOverrides: {},
        sourceRevisions: {},
        textOverlays: {},
        shaderOverlays: {},
        diagnostics: [],
        completeProject: { schema: 'noveltea.authoring.project', rooms: {} },
      },
    });
    await expect(complete).resolves.toMatchObject({ completeProject: { rooms: {} } });
    workers[0]!.emit('message', {
      type: 'delta',
      sessionId: 'A',
      generation: 1,
      sequence: 2,
      observation,
      changedRecords: [],
      changedSourcePaths: [],
    });
    expect(failures).toEqual(['Out-of-order native Project delta.']);
    expect(workers[0]!.terminated).toBe(true);
    await expect(bridge.request({ operation: 'observe' })).rejects.toThrow('unavailable');
    const restarted = bridge.open('A');
    workers[1]!.emit('message', {
      type: 'snapshot',
      sessionId: 'A',
      generation: 3,
      sequence: 0,
      snapshot: initial,
    });
    await expect(restarted).resolves.toMatchObject({ generation: 3 });
    const pending = bridge.request({ operation: 'observe' });
    workers[1]!.emit('error', new Error('native worker crashed'));
    await expect(pending).rejects.toThrow('native worker crashed');
    expect(failures).toContain('native worker crashed');
  });
});

const addon = process.env.NOVELTEA_AUTHORING_NODE_ADDON;
const compiledWorker = path.resolve(
  process.cwd(),
  'dist-electron/authoring-worker/native-authoring-worker.cjs',
);
describe.skipIf(!addon)('native Node-API addon through real Electron-compatible worker', () => {
  it('projects actual native unchanged and bounded delta replies identically to fresh full snapshots', async () => {
    const root = await mkdtemp(path.join(tmpdir(), 'noveltea-graph-transport-'));
    let bridge: NativeAuthoringSessionBridge | undefined;
    try {
      await cp(path.resolve(process.cwd(), '../tests/projects/feature-lab'), root, {
        recursive: true,
        filter: (file) => !file.split(path.sep).includes('.noveltea'),
      });
      await mkdir(path.join(root, 'records/stages'), { recursive: true });
      await writeFile(
        path.join(root, 'records/stages/graph-probe.yaml'),
        [
          'id: graph-probe',
          'label: Graph probe',
          'data:',
          '  space: world-3d',
          '  nodes:',
          '    - id: camera',
          '      camera:',
          '        projection: perspective-3d',
          '    - id: box',
          '      transform:',
          '        position: [0, 0, 0]',
          '      mesh:',
          '        primitive: box',
          '',
        ].join('\n'),
      );
      bridge = new NativeAuthoringSessionBridge(
        { requireActiveProjectRoot: () => root, isCurrent: () => true },
        { addonPath: path.resolve(addon!), workerScript: compiledWorker, pollIntervalMs: 0 },
      );
      const working = new NativeAuthoringWorkingProject(bridge);
      await working.open('graph-transport');
      const initial = await working.semanticGraph();
      const project = (graph: typeof initial) =>
        projectNativeGraphForRenderer(graph, 'instance', graph.workingRevision, {
          readOnlyScopedPreview: true,
        });
      const contents = (snapshot: NativeRendererGraphSnapshot) => ({
        native: snapshot.nativeGraph,
        nodes: [...snapshot.graph.nodesByKey],
        edges: [...snapshot.graph.edgesById],
        incoming: [...snapshot.graph.incomingEdgeIdsByNodeKey],
        outgoing: [...snapshot.graph.outgoingEdgeIdsByNodeKey],
        owned: [...snapshot.graph.sourceNodeKeysByOwnedPath],
        diagnostics: snapshot.graph.diagnostics,
      });
      let resident = project(initial);
      const position = '/stages/graph-probe/data/nodes/1/transform/position';
      const transformed = await working.applyAction(
        [{ op: 'replace', path: position, value: [10, 20, 0] }],
        [{ op: 'replace', path: position, value: [0, 0, 0] }],
      );
      expect(transformed.accepted, transformed.error).toBe(true);
      expect(transformed.graphProof.graphGeneration).toBe(initial.graphGeneration);
      const unchanged = await working.semanticGraph(initial.graphGeneration);
      expect(unchanged.mode).toBe('unchanged');
      resident = {
        ...resident,
        projectRevision: 1,
        nativeGraph: stampNativeGraph(resident.nativeGraph, 1),
      };
      expect(contents(resident)).toEqual(contents(project(await working.semanticGraph())));
      const label = '/stages/graph-probe/label';
      for (const [from, to] of [
        ['Graph probe', 'Renamed probe'],
        ['Renamed probe', 'Graph probe'],
      ] as const) {
        const edited = await working.applyAction(
          [{ op: 'replace', path: label, value: to }],
          [{ op: 'replace', path: label, value: from }],
        );
        expect(edited.accepted, edited.error).toBe(true);
        const reply = await working.semanticGraph(resident.nativeGraph.graphGeneration);
        expect(reply.mode).toBe('delta');
        if (reply.mode !== 'delta') throw new Error('Expected a bounded native delta.');
        resident = projectNativeGraphDelta(resident, reply, reply.workingRevision);
        expect(contents(resident)).toEqual(contents(project(await working.semanticGraph())));
      }
      const scriptPath = 'scripts/feature-lab-bootstrap.lua';
      const original = await readFile(path.join(root, scriptPath), 'utf8');
      const staged = await working.stageTextSource(
        scriptPath,
        original + '\nlocal graphProbe = "graph-probe"\n',
      );
      expect(staged.accepted, staged.error).toBe(true);
      const textReply = await working.semanticGraph(resident.nativeGraph.graphGeneration);
      expect(textReply.mode).not.toBe('unchanged');
      resident =
        textReply.mode === 'delta'
          ? projectNativeGraphDelta(resident, textReply, textReply.workingRevision)
          : project(await working.semanticGraph());
      expect(contents(resident)).toEqual(contents(project(await working.semanticGraph())));
    } finally {
      await bridge?.closeAndWait();
      await rm(root, { recursive: true, force: true });
    }
  }, 30000);

  it('mirrors existing multi-owner editor actions, undo, invalid input and conflict-safe replay', async () => {
    const root = await mkdtemp(path.join(tmpdir(), 'noveltea-working-'));
    const fixture = path.resolve(process.cwd(), '../tests/projects/feature-lab');
    const roomId = 'room-lifecycle-roundtrip';
    const owner = `rooms/${roomId}`;
    const roomPath = path.join(root, 'records/rooms', `${roomId}.yaml`);
    let bridge: NativeAuthoringSessionBridge | undefined;
    try {
      for (const file of [
        'project.yaml',
        'traits.yaml',
        'editor.yaml',
        'i18n/project.yaml',
        'i18n/messages.yaml',
        'i18n/usage-notes.yaml',
        'i18n/tracking.yaml',
        'i18n/orphans.yaml',
        `records/rooms/${roomId}.yaml`,
      ]) {
        await mkdir(path.dirname(path.join(root, file)), { recursive: true });
        await copyFile(path.join(fixture, file), path.join(root, file));
      }
      // This fixture deliberately copies only a Room and a Map, not the Lab's
      // Interactable Definitions or the Rooms that own its Instances.
      const projectPath = path.join(root, 'project.yaml');
      const project = parseDocument(await readFile(projectPath, 'utf8'));
      project.set('interactableInstances', {});
      await writeFile(projectPath, project.toString());
      // Native localization admission (#491) requires both canonical source
      // directories, including when the fixture has no locale/asset overrides.
      await mkdir(path.join(root, 'i18n/locales'), { recursive: true });
      await mkdir(path.join(root, 'i18n/assets'), { recursive: true });
      await mkdir(path.join(root, 'records/maps'), { recursive: true });
      await writeFile(
        path.join(root, 'records/maps/world.yaml'),
        'id: world\nlabel: World\ndata:\n  locations:\n    - id: foyer\n      room: foyer\n    - id: hall\n      room: hall\n  connections: []\n',
      );
      bridge = new NativeAuthoringSessionBridge(
        { requireActiveProjectRoot: () => root, isCurrent: () => true },
        { addonPath: path.resolve(addon!), workerScript: compiledWorker, pollIntervalMs: 0 },
      );
      const working = new NativeAuthoringWorkingProject(bridge);
      const initial = await working.open('working-certification');
      const graph = await working.semanticGraph();
      expect(Object.isFrozen(graph)).toBe(true);
      expect(Object.isFrozen(graph.nodes)).toBe(true);
      expect(Object.isFrozen(graph.nodes[0])).toBe(true);
      expect(await working.semanticGraph(graph.graphGeneration)).toEqual({
        mode: 'unchanged',
        projectSessionId: graph.projectSessionId,
        generation: graph.generation,
        workingRevision: 0,
        graphGeneration: graph.graphGeneration,
      });
      expect(graph).toMatchObject({
        projectSessionId: 'working-certification',
        workingRevision: 0,
        sourceRevisions: { 'project.yaml': expect.stringMatching(/^xxh3-128:/u) },
      });
      expect(
        graph.nodes.some((node) => node.key.kind === 'record' && node.key.collection === 'rooms'),
      ).toBe(true);
      expect(
        graph.nodes.some((node) => node.key.kind === 'record' && node.key.collection === 'maps'),
      ).toBe(true);
      expect(working.snapshot()?.recordSnapshots).toEqual({});
      expect(await working.inspectRecord(owner)).toMatchObject({
        accepted: true,
        snapshot: {
          workingRevision: 0,
          dirty: false,
          recordSnapshots: { [owner]: { source: { label: 'Lifecycle Round Trip' } } },
        },
      });
      expect(await working.inspectRecord('maps/world')).toMatchObject({
        accepted: true,
        snapshot: {
          recordSnapshots: { 'maps/world': { source: { label: 'World' } } },
        },
      });
      const targeted = await bridge.request({ operation: 'inspect', owner });
      expect(
        targeted && 'accepted' in targeted && Object.keys(targeted.snapshot.recordSnapshots ?? {}),
      ).toEqual([owner]);
      expect(working.historyCursor()).toBe(0);
      const projectName = (initial.source as { project: { name: string } }).project.name;
      const originalRoomSource = await readFile(roomPath, 'utf8');
      const roomLabel = '/rooms/room-lifecycle-roundtrip/label';
      const projectLabel = '/project/name';
      const mapLabel = '/maps/world/label';
      const forward = [
        { op: 'replace' as const, path: roomLabel, value: 'Changed in editor' },
        { op: 'replace' as const, path: projectLabel, value: 'Changed project' },
        { op: 'replace' as const, path: mapLabel, value: 'Changed Map' },
      ];
      const inverse = [
        { op: 'replace' as const, path: mapLabel, value: 'World' },
        { op: 'replace' as const, path: projectLabel, value: projectName },
        { op: 'replace' as const, path: roomLabel, value: 'Lifecycle Round Trip' },
      ];
      const edited = await working.applyAction(forward, inverse);
      expect(edited, JSON.stringify(edited.projectDiagnostics?.slice(0, 5))).toMatchObject({
        accepted: true,
        affectedRecords: ['maps/world', 'project', owner],
        baseWorkingRevision: 0,
        workingRevision: 1,
        projectDirty: true,
        projectValid: true,
      });
      expect(working.snapshot()?.recordSnapshots?.[owner]?.source).toMatchObject({
        label: 'Changed in editor',
      });
      expect(working.snapshot()?.recordSnapshots?.['maps/world']?.source).toMatchObject({
        label: 'Changed Map',
      });
      const changedGraph = await working.semanticGraph(graph.graphGeneration);
      expect(changedGraph.mode).not.toBe('unchanged');
      expect(changedGraph.graphGeneration).toBeGreaterThan(graph.graphGeneration);
      expect(changedGraph.workingRevision).toBe(1);
      if (changedGraph.mode === 'delta')
        expect(changedGraph.nodes.added).toEqual(
          expect.arrayContaining([expect.objectContaining({ label: 'Changed in editor' })]),
        );
      expect(await working.semanticGraph(changedGraph.graphGeneration)).toMatchObject({
        mode: 'unchanged',
        workingRevision: 1,
        graphGeneration: changedGraph.graphGeneration,
      });
      const dirtyValidation = await working.validateWorking();
      expect(dirtyValidation.workingRevision).toBe(1);
      if (process.platform === 'linux') {
        expect(dirtyValidation.work?.sourceCaptures).toBe(0);
      }
      const repeatedValidation = await working.validateWorking();
      expect(repeatedValidation.diagnostics).toEqual(dirtyValidation.diagnostics);
      expect(repeatedValidation.work?.recordContributions).toBe(0);
      if (process.platform === 'linux') {
        expect(repeatedValidation.work?.sourceCaptures).toBe(0);
      }
      const blockedSave = await bridge.request({
        operation: 'save',
        diskRevision: initial.diskSourceRevision,
      });
      expect(blockedSave).toMatchObject({
        accepted: false,
        error: expect.stringContaining('Cannot partially save dirty native Project owner'),
      });
      expect(await readFile(roomPath, 'utf8')).toBe(originalRoomSource);
      const beforeUndoDiagnostics = working.snapshot()?.diagnostics;
      const undo = await working.undo();
      expect(undo.workingRevision).toBe(2);
      expect(undo.diagnosticsGeneration).toBe(edited.diagnosticsGeneration);
      expect(undo.projectDiagnostics).toBeNull();
      expect(working.snapshot()?.diagnostics).toBe(beforeUndoDiagnostics);
      expect(working.snapshot()?.dirty).toBe(false);
      expect(working.historyCursor()).toBe(0);
      expect((await working.redo()).workingRevision).toBe(3);
      expect(working.historyCursor()).toBe(1);
      const duplicateAdd = await working.applyAction(
        [{ op: 'add', path: roomLabel, value: 'Invalid duplicate add' }],
        [],
      );
      expect(duplicateAdd.accepted).toBe(false);
      expect(working.snapshot()?.workingRevision).toBe(3);
      const netNoOp = await working.applyAction(
        [
          { op: 'replace', path: roomLabel, value: 'Temporary' },
          { op: 'replace', path: roomLabel, value: 'Changed in editor' },
        ],
        [],
      );
      expect(netNoOp).toMatchObject({ accepted: true, affectedRecords: [] });
      expect(working.snapshot()?.workingRevision).toBe(3);
      expect(working.historyCursor()).toBe(1);

      working.setPendingFieldText(
        '/rooms/room-lifecycle-roundtrip/data/stages/0/inline/nodes/0/camera/referenceSize/0',
        'not-a-number',
      );
      expect(
        working.pendingFieldText(
          '/rooms/room-lifecycle-roundtrip/data/stages/0/inline/nodes/0/camera/referenceSize/0',
        ),
      ).toBe('not-a-number');
      expect(working.snapshot()?.recordSnapshots?.[owner]?.source).toMatchObject({
        data: {
          stages: [
            expect.objectContaining({
              inline: expect.objectContaining({
                nodes: expect.arrayContaining([
                  expect.objectContaining({
                    camera: expect.objectContaining({ referenceSize: [1920, 1080] }),
                  }),
                ]),
                cast: expect.arrayContaining([
                  expect.objectContaining({ id: 'guide', character: 'pilot-guide' }),
                ]),
              }),
            }),
          ],
        },
      });
      const width =
        '/rooms/room-lifecycle-roundtrip/data/stages/0/inline/nodes/0/camera/referenceSize/0';
      const invalid = await working.applyAction(
        [{ op: 'replace', path: width, value: -1 }],
        [{ op: 'replace', path: width, value: 1920 }],
      );
      expect(invalid).toMatchObject({ accepted: true, projectValid: false });
      expect(invalid.projectDiagnostics?.some((entry) => entry.path === width)).toBe(true);
      const repaired = await working.undo();
      expect(repaired.projectValid).toBe(true);
      expect(repaired.diagnosticsGeneration).toBeGreaterThan(invalid.diagnosticsGeneration);
      expect(repaired.projectDiagnostics).not.toBeNull();
      expect(working.snapshot()?.diagnostics).toEqual(repaired.projectDiagnostics);
      const beforeRejected = working.snapshot();
      const rejected = await working.applyAction(
        [
          { op: 'replace', path: projectLabel, value: 'Should roll back project' },
          { op: 'replace', path: roomLabel, value: 'Should roll back' },
          { op: 'replace', path: '/rooms/room-lifecycle-roundtrip/missing/field', value: 2 },
        ],
        [{ op: 'replace', path: roomLabel, value: 'Changed in editor' }],
      );
      expect(rejected.accepted).toBe(false);
      expect(working.snapshot()).toEqual(beforeRejected);
      expect(working.snapshot()?.recordSnapshots?.[owner]?.source).toMatchObject({
        label: 'Changed in editor',
      });
      expect(working.snapshot()?.source).toMatchObject({
        project: { name: 'Changed project' },
      });

      bridge.close();
      const replayed = await working.reopenAndReplay('working-certification');
      // A cold native session rebuilds the checkpoint from its dirty owner
      // deltas, not the prior session's intermediate undo/redo revision count.
      expect(replayed.workingRevision).toBeGreaterThan(0);
      expect(replayed.recordSnapshots?.[owner]?.source).toMatchObject({
        label: 'Changed in editor',
        data: {
          stages: [
            expect.objectContaining({
              inline: expect.objectContaining({
                nodes: expect.arrayContaining([
                  expect.objectContaining({
                    camera: expect.objectContaining({ referenceSize: [1920, 1080] }),
                  }),
                ]),
                cast: expect.arrayContaining([
                  expect.objectContaining({ id: 'guide', character: 'pilot-guide' }),
                ]),
              }),
            }),
          ],
        },
      });
      expect(replayed.recordSnapshots?.['maps/world']?.source).toMatchObject({
        label: 'Changed Map',
      });
      expect(working.pendingFieldText(width)).toBe('not-a-number');
      const effectiveRoom = working.snapshot()?.recordSnapshots?.[owner]?.normalized;
      if (!effectiveRoom) throw new Error('Missing effective native Room for editor command test.');
      const editorCommand = executeCommand(
        createInitialCommandBusState({
          rooms: { [roomId]: effectiveRoom },
        } as unknown as JsonValue),
        {
          type: 'project.replaceAtPath',
          payload: { path: roomLabel, value: 'Existing command handler' },
          originSaveUnitId: `record:rooms:${roomId}`,
          persistencePolicy: 'manual-save',
        },
      );
      expect(editorCommand.ok).toBe(true);
      expect(editorCommand.historyEntry?.inversePatches).toEqual([
        { op: 'replace', path: roomLabel, value: 'Changed in editor' },
      ]);
      const fromExistingCommand = await working.applyAction(
        editorCommand.historyEntry!.patches,
        editorCommand.historyEntry!.inversePatches,
      );
      expect(fromExistingCommand).toMatchObject({
        accepted: true,
        affectedRecords: [owner],
        affectedSnapshots: { [owner]: { source: { label: 'Existing command handler' } } },
      });
      expect(Object.keys(fromExistingCommand.affectedSnapshots)).toEqual([owner]);
      expect(fromExistingCommand).not.toHaveProperty('snapshot');
      expect(fromExistingCommand.affectedSnapshots).not.toHaveProperty('project');
      const captured = working.recoverySnapshot()!;
      const priorManifestEvidence = working.dirtyCheckpoint().ownerEvidence?.project;
      expect(priorManifestEvidence).toBeDefined();
      expect((await working.undo()).affectedSnapshots[owner]?.source).toMatchObject({
        label: 'Changed in editor',
      });
      expect(captured.recordSnapshots?.[owner]?.source).toMatchObject({
        label: 'Existing command handler',
      });
      expect(working.dirtyCheckpoint().ownerEvidence?.project).toBe(priorManifestEvidence);
      const prepared = await working.prepareWorking();
      expect(prepared).toMatchObject({
        accepted: true,
        project: { project: { name: 'Changed project' } },
        recordOverrides: { rooms: { [roomId]: { label: 'Changed in editor' } } },
      });
      await expect(
        bridge.request({
          operation: 'prepareWorking',
          expectedRevision: prepared.workingRevision - 1,
          testId: '',
        }),
      ).resolves.toMatchObject({
        accepted: false,
        error: 'Stale working Project preparation revision.',
      });
      bridge.close();
      await expect(working.reopenAndReplay('different-session')).rejects.toThrow(
        'different Project session',
      );
      await writeFile(roomPath, originalRoomSource + '\n# another process modified this source\n');
      // A comment-only disk edit is now reconciled on cold replay: its exact
      // bytes have changed, but its semantic YAML paths do not overlap L.
      const recovered = await working.reopenAndReplay('working-certification');
      expect(recovered.recordSnapshots?.[owner]?.source).toMatchObject({
        label: 'Changed in editor',
      });
      expect(recovered.recordSnapshots?.[owner]?.conflictingPaths).toEqual([]);
      expect(await readFile(roomPath, 'utf8')).toContain('another process modified');
    } finally {
      await bridge?.closeAndWait();
      await rm(root, { recursive: true, force: true });
    }
  }, 120_000);

  it('publishes a verified external change through automatic watcher polling', async () => {
    const root = await mkdtemp(path.join(tmpdir(), 'noveltea-watcher-'));
    const fixture = path.resolve(process.cwd(), '../tests/projects/feature-lab');
    const relative = 'records/rooms/room-lifecycle-roundtrip.yaml';
    const roomPath = path.join(root, relative);
    let bridge: NativeAuthoringSessionBridge | undefined;
    try {
      for (const file of [
        'project.yaml',
        'traits.yaml',
        'editor.yaml',
        'i18n/project.yaml',
        'i18n/messages.yaml',
        'i18n/usage-notes.yaml',
        'i18n/tracking.yaml',
        'i18n/orphans.yaml',
        relative,
      ]) {
        await mkdir(path.dirname(path.join(root, file)), { recursive: true });
        await copyFile(path.join(fixture, file), path.join(root, file));
      }
      await mkdir(path.join(root, 'i18n/locales'), { recursive: true });
      await mkdir(path.join(root, 'i18n/assets'), { recursive: true });
      bridge = new NativeAuthoringSessionBridge(
        { requireActiveProjectRoot: () => root, isCurrent: () => true },
        { addonPath: path.resolve(addon!), workerScript: compiledWorker, pollIntervalMs: 100 },
      );
      await bridge.open('automatic-watcher');
      // Wait for the actual matching event. The timeout is a liveness guard,
      // not a sleep used to guess when the filesystem observation finished.
      const observedRevision = new Promise<string>((resolve, reject) => {
        const watchdog = setTimeout(() => {
          unsubscribe();
          reject(new Error('Native watcher did not publish the changed Room.'));
        }, 15_000);
        const unsubscribe = bridge!.subscribe((event) => {
          if (!event.changedSourcePaths.includes(relative)) return;
          clearTimeout(watchdog);
          unsubscribe();
          resolve(event.observation.revisions[relative] ?? '');
        });
      });
      await writeFile(roomPath, (await readFile(roomPath, 'utf8')) + '\n# external source edit\n');
      await expect(observedRevision).resolves.toMatch(/^xxh3-128:[0-9a-f]{32}$/u);
    } finally {
      await bridge?.closeAndWait();
      await rm(root, { recursive: true, force: true });
    }
  }, 30_000);

  it('opens Project snapshot, explicitly observes external deltas and restarts safely', async () => {
    const root = await mkdtemp(path.join(tmpdir(), 'noveltea-worker-'));
    let bridge: NativeAuthoringSessionBridge | undefined;
    try {
      const fixture = path.resolve(process.cwd(), '../tests/projects/feature-lab');
      for (const file of [
        'project.yaml',
        'traits.yaml',
        'editor.yaml',
        'i18n/project.yaml',
        'i18n/messages.yaml',
        'i18n/usage-notes.yaml',
        'i18n/tracking.yaml',
        'i18n/orphans.yaml',
      ]) {
        await mkdir(path.dirname(path.join(root, file)), { recursive: true });
        await copyFile(path.join(fixture, file), path.join(root, file));
      }
      await mkdir(path.join(root, 'i18n/locales'), { recursive: true });
      await mkdir(path.join(root, 'i18n/assets'), { recursive: true });
      await mkdir(path.join(root, 'records/rooms'), { recursive: true });
      const roomPath = path.join(root, 'records/rooms/room-lifecycle-roundtrip.yaml');
      await copyFile(path.join(fixture, 'records/rooms/room-lifecycle-roundtrip.yaml'), roomPath);
      let active = 'certified-A';
      bridge = new NativeAuthoringSessionBridge(
        {
          requireActiveProjectRoot: (id) => {
            if (id !== active) throw new Error('Stale test session.');
            return root;
          },
          isCurrent: (id) => id === active,
        },
        { addonPath: path.resolve(addon!), workerScript: compiledWorker, pollIntervalMs: 0 },
      );
      const changes: string[][] = [];
      const verifiedRevisions: string[] = [];
      const sourceErrors: string[] = [];
      bridge.subscribe((event) => {
        changes.push(event.changedRecords);
        verifiedRevisions.push(...Object.values(event.observation.revisions));
        if (event.observation.error) sourceErrors.push(event.observation.error);
        for (const entry of event.observation.recordDiagnostics) sourceErrors.push(entry.message);
      });
      const first = await bridge.open(active);
      expect(first.snapshot.source).toMatchObject({ schema: 'noveltea.project.workspace' });
      expect(first.snapshot.inventory).toContain('records/rooms/room-lifecycle-roundtrip.yaml');
      await writeFile(roomPath, (await readFile(roomPath, 'utf8')) + '\n# external source edit\n');
      const reported = await bridge.request({ operation: 'observe' });
      expect(reported).toMatchObject({
        changed: ['records/rooms/room-lifecycle-roundtrip.yaml'],
      });
      expect(changes).toContainEqual(['rooms/room-lifecycle-roundtrip']);
      expect(verifiedRevisions).toEqual([expect.stringMatching(/^xxh3-128:[0-9a-f]{32}$/u)]);
      const modified = bridge.request({
        operation: 'patch',
        expectedRevision: 0,
        patches: [{ operation: 'replace', path: '/project/name', value: 'Worker-certified name' }],
      });
      const unchanged = bridge.request({ operation: 'observe' });
      await expect(modified).resolves.toMatchObject({
        accepted: true,
        workingRevision: 1,
        projectDirty: true,
      });
      await expect(unchanged).resolves.toMatchObject({
        authoritative: true,
        unchanged: true,
      });
      // The read-only physical observer must not undo or reorder the working mutation.
      const outOfDate = bridge.request({
        operation: 'patch',
        expectedRevision: 0,
        patches: [{ operation: 'replace', path: '/project/name', value: 'stale' }],
      });
      await expect(outOfDate).resolves.toMatchObject({
        accepted: false,
        workingRevision: 1,
      });
      const originalRoom = await readFile(roomPath, 'utf8');
      expect(originalRoom).toContain('direction: east');
      await writeFile(roomPath, originalRoom.replace('direction: east', 'direction: west'));
      const invalidRoom = await bridge.request({ operation: 'observe' });
      const directionPath = '/rooms/room-lifecycle-roundtrip/data/exits/1/direction';
      expect(invalidRoom).toMatchObject({
        authoritative: true,
        recordDiagnostics: [
          expect.objectContaining({
            path: directionPath,
            code: 'room.exit.direction-duplicate',
            severity: 'error',
          }),
        ],
      });
      // Diagnostics must persist even if a subsequent observation reports no new bytes.
      const repeated = await bridge.request({ operation: 'observe' });
      expect(repeated).toMatchObject({
        unchanged: true,
        recordDiagnostics: [expect.objectContaining({ path: directionPath })],
      });
      await writeFile(roomPath, originalRoom);
      const repairedRoom = await bridge.request({ operation: 'observe' });
      expect(repairedRoom).toMatchObject({ authoritative: true, recordDiagnostics: [] });
      await mkdir(path.join(root, 'records/maps'), { recursive: true });
      const mapPath = path.join(root, 'records/maps/world.yaml');
      const duplicateMap = [
        'id: world',
        'label: World',
        'data:',
        '  locations:',
        '    - id: foyer',
        '      room: foyer',
        '    - id: hall',
        '      room: foyer',
        '  connections: []',
        '',
      ].join('\n');
      await writeFile(mapPath, duplicateMap);
      const invalidMap = await bridge.request({ operation: 'observe' });
      expect(invalidMap).toMatchObject({
        recordDiagnostics: expect.arrayContaining([
          expect.objectContaining({
            path: '/maps/world/data/locations/1/room/$ref',
            code: 'map.location.room-duplicate',
          }),
        ]),
      });
      await writeFile(
        mapPath,
        duplicateMap.replace('room: foyer\n  connections:', 'room: hall\n  connections:'),
      );
      const repairedMap = await bridge.request({ operation: 'observe' });
      expect(repairedMap).toMatchObject({ recordDiagnostics: [] });
      // Malformed external source bytes remain attributable to this record:
      // preserve diagnostic navigation while blocking writes to that owner.
      await writeFile(roomPath, 'invalid: [');
      const malformed = await bridge.request({ operation: 'observe' });
      expect(malformed).toMatchObject({
        authoritative: false,
        scopedAuthority: true,
        invalidSources: [
          expect.objectContaining({
            path: 'records/rooms/room-lifecycle-roundtrip.yaml',
          }),
        ],
        recordDiagnostics: [
          {
            path: '/rooms/room-lifecycle-roundtrip',
            code: 'source.yaml',
          },
        ],
      });
      expect(sourceErrors.length).toBeGreaterThan(0);
      await copyFile(path.join(fixture, 'records/rooms/room-lifecycle-roundtrip.yaml'), roomPath);
      const repaired = await bridge.request({ operation: 'observe' });
      expect(repaired).toMatchObject({ authoritative: true });
      active = 'certified-B';
      const reopened = await bridge.open(active);
      expect(reopened.sessionId).toBe('certified-B');
      const failed = bridge.request({
        operation: 'patch',
        expectedRevision: 999,
        patches: [{ operation: 'replace', path: '/project/name', value: 'stale' }],
      });
      await expect(failed).resolves.toMatchObject({ accepted: false });
      await bridge.closeAndWait();
      await expect(bridge.request({ operation: 'observe' })).rejects.toThrow();
      await rm(path.join(root, 'project.yaml'));
      await expect(bridge.open(active)).rejects.toThrow('Native Project open failed');
      await copyFile(path.join(fixture, 'project.yaml'), path.join(root, 'project.yaml'));
      await expect(bridge.open(active)).resolves.toMatchObject({ sessionId: active });
      await bridge.closeAndWait();
    } finally {
      await bridge?.closeAndWait();
      await rm(root, { recursive: true, force: true });
    }
  }, 30_000);
});
