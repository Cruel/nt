import { cp, mkdtemp, readFile, rm } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { describe, expect, it } from 'vite-plus/test';
import { NativeAuthoringSessionBridge } from '../../main/services/native-authoring-session-bridge';
import { NativeAuthoringWorkingProject } from '../../main/services/native-authoring-working-project';
import {
  nativeFocusedWorkingPreparationSchema,
  nativeFocusedWorkingRequestSchema,
  type NativeFocusedWorkingRequest,
} from '../../main/services/native-authoring-worker-contract';

const stageRequest = {
  subject: 'stage',
  recordId: 'layered',
  locale: '',
  displayPreference: { mode: 'project' },
  previewInputs: { sampleTimeMs: null },
} satisfies NativeFocusedWorkingRequest;

describe('native focused working transport admission', () => {
  it('rejects foreign resource families and preview inputs on the wrong subject', () => {
    expect(nativeFocusedWorkingRequestSchema.safeParse(stageRequest).success).toBe(true);
    expect(
      nativeFocusedWorkingRequestSchema.safeParse({
        ...stageRequest,
        previewInputs: { testInputs: {} },
      }).success,
    ).toBe(false);
    expect(
      nativeFocusedWorkingRequestSchema.safeParse({
        ...stageRequest,
        subject: 'composition',
        previewInputs: { testInputs: { target: { $ref: { collection: 'rooms', id: 'hall' } } } },
      }).success,
    ).toBe(false);
  });

  it('cannot admit detached content without graph and physical overlay proof', () => {
    const reply = {
      accepted: true,
      error: '',
      workingRevision: 3,
      graphGeneration: 1,
      owners: ['stages/layered'],
      project: { stages: { layered: {} } },
      locale: 'en',
      sourceRevision: 'xxh3-128:' + '0'.repeat(32),
      sourceRevisions: { 'layout.rml': 'absent' },
      textOverlays: { 'layout.rml': '<rml/>' },
      shaderOverlays: {},
      localizedAssets: {},
      diagnostics: [],
    };
    expect(nativeFocusedWorkingPreparationSchema.safeParse(reply).success).toBe(true);
    expect(
      nativeFocusedWorkingPreparationSchema.safeParse({ ...reply, graphGeneration: null }).success,
    ).toBe(false);
    expect(
      nativeFocusedWorkingPreparationSchema.safeParse({ ...reply, sourceRevisions: {} }).success,
    ).toBe(false);
  });
});

const addon = process.env.NOVELTEA_AUTHORING_NODE_ADDON;
describe.skipIf(!addon)('focused preparation through the real native working worker', () => {
  it('captures unsaved edits, rejects stale revisions and does not mutate saved sources', async () => {
    const root = await mkdtemp(path.join(tmpdir(), 'noveltea-focused-working-'));
    let bridge: NativeAuthoringSessionBridge | undefined;
    try {
      await cp(path.resolve(process.cwd(), '../tests/projects/spatial-reference-a'), root, {
        recursive: true,
        filter: (file) => !file.split(path.sep).includes('.noveltea'),
      });
      const source = path.join(root, 'records/stages/layered.yaml');
      const saved = await readFile(source, 'utf8');
      bridge = new NativeAuthoringSessionBridge(
        { requireActiveProjectRoot: () => root, isCurrent: () => true },
        {
          addonPath: path.resolve(addon!),
          workerScript: path.resolve(
            process.cwd(),
            'dist-electron/authoring-worker/native-authoring-worker.cjs',
          ),
          pollIntervalMs: 0,
        },
      );
      const working = new NativeAuthoringWorkingProject(bridge);
      await working.open('focused-working');
      const revision = working.workingRevision()!;
      const first = await working.prepareFocusedWorking(revision, stageRequest);
      expect(first.accepted, first.error).toBe(true);
      expect(first.owners).toContain('compositions/layers');
      expect(first.owners).not.toContain('stages/layered-pan');
      expect(first.locale).toBe('en');
      expect(first.sourceRevisions['assets/images/red.png']).toMatch(/^xxh3-128:/);
      expect(await working.prepareFocusedWorking(revision, stageRequest)).toEqual(first);

      const label = '/stages/layered/label';
      const edited = await working.applyAction(
        [{ op: 'replace', path: label, value: 'Unsaved focused Stage' }],
        [],
      );
      expect(edited.accepted, edited.error).toBe(true);
      const current = await working.prepareFocusedWorking(edited.workingRevision, stageRequest);
      expect(current.accepted, current.error).toBe(true);
      expect(current.project).toMatchObject({
        stages: { layered: { label: 'Unsaved focused Stage' } },
      });
      expect(current.sourceRevision).not.toBe(first.sourceRevision);
      expect(first.project).not.toEqual(current.project);
      expect(await readFile(source, 'utf8')).toBe(saved);
      await expect(working.prepareFocusedWorking(revision, stageRequest)).rejects.toThrow('Stale');
      const stale = await bridge.request({
        operation: 'prepareFocusedWorking',
        expectedRevision: revision,
        request: stageRequest,
      });
      expect(stale).toMatchObject({ accepted: false, project: null, sourceRevision: null });

      const composition = await working.prepareFocusedWorking(edited.workingRevision, {
        ...stageRequest,
        subject: 'composition',
        recordId: 'layers',
        previewInputs: {
          sampleTimeMs: null,
          space: 'canvas-2d',
          testInputs: { replacement: { $ref: { collection: 'assets', id: 'green' } } },
        },
      });
      expect(composition.accepted, composition.error).toBe(true);
      expect(composition.owners).toContain('assets/green');
    } finally {
      await bridge?.closeAndWait();
      await rm(root, { recursive: true, force: true });
    }
  }, 120_000);
});
