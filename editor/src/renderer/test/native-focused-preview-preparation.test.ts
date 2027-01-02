import { cp, mkdtemp, readFile, rm, writeFile } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { describe, expect, it, vi } from 'vite-plus/test';
import {
  prepareNativeFocusedWorking,
  type FocusedHostPreparationRequest,
} from '../../main/services/native-focused-preview-preparation';
import { NativeAuthoringSessionBridge } from '../../main/services/native-authoring-session-bridge';
import { NativeAuthoringWorkingProject } from '../../main/services/native-authoring-working-project';
import {
  nativeFocusedWorkingPreparationSchema,
  nativeFocusedWorkingRequestSchema,
  type NativeFocusedWorkingRequest,
} from '../../main/services/native-authoring-worker-contract';
import {
  transportPinnedFocusedDocument,
  projectNativeManifest,
} from '../../shared/focused-preview-contracts';
import { EnginePreviewServer } from '../../main/engine-preview-server';
import { roomPreviewDocumentSchema } from '../../shared/project-schema/room-preview';
import { spawnSync } from 'node:child_process';
import {
  PSEUDO_PREVIEW_LOCALE,
  pseudoLocalizeText,
  pseudoLocalizedBoundaries,
  pseudoLocalizeRmlMessages,
} from '../../shared/pseudo-localization';
import type { AuthoringProject } from '../../shared/project-schema/authoring-project';

vi.mock('electron', () => ({
  app: { isPackaged: false, getAppPath: () => process.cwd() },
}));

const stageRequest = {
  subject: 'stage',
  recordId: 'layered',
  locale: '',
  displayPreference: { mode: 'project' },
  previewInputs: { sampleTimeMs: null },
} satisfies NativeFocusedWorkingRequest;

function hostFixture() {
  const proof = {
    accepted: true,
    error: '',
    workingRevision: 3,
    graphGeneration: 1,
    owners: ['stages/layered'],
    project: { stages: { layered: {} } },
    locale: 'en',
    sourceRevision: 'xxh3-128:' + '0'.repeat(32),
    sourceRevisions: {},
    textOverlays: {},
    shaderOverlays: {},
    localizedAssets: {},
    diagnostics: [],
  };
  const sourceRevision = 'sha256:' + '1'.repeat(64);
  const resourceRevision = 'sha256:' + '2'.repeat(64);
  const reply = (payload: FocusedHostPreparationRequest) => ({
    ok: true,
    workingRevision: 3,
    admissionSourceRevision: proof.sourceRevision,
    sourceRevision,
    document: {
      protocol: 'noveltea.focused-editor-document',
      protocolVersion: 1,
      requestId: payload.requestId,
      applySequence: 1,
      projectInstanceId: sourceRevision,
      resourceStageGeneration: 1,
      kind: 'stage-preview',
      recordId: 'layered',
      revision: 'sha256:' + '3'.repeat(64),
      resourceRevision,
      resources: [],
      data: {},
    },
    diagnostics: [],
  });
  const release = vi.fn(async () => undefined);
  const registration = vi.fn(async () => ({ fetchPaths: {}, release }));
  const invoke = vi.fn(
    async (payload: FocusedHostPreparationRequest, _options?: { signal?: AbortSignal }) =>
      reply(payload),
  );
  const capture = vi.fn(async () => proof);
  const isCurrent = vi.fn(() => true);
  const generation = vi.fn(() => 1);
  const options = {
    projectSessionId: 'current',
    projectRoot: '/trusted/project',
    expectedWorkingRevision: 3,
    request: stageRequest,
    shaderVariant: 'essl-300' as const,
    previewServer: { captureFocusedGeneration: generation, registerFocusedAssets: registration },
    captureSnapshot: capture,
    isCurrent,
    invoke,
  };
  return {
    options,
    proof,
    reply,
    release,
    registration,
    invoke,
    capture,
    isCurrent,
    generation,
    resourceRevision,
  };
}

describe('focused main-owned preparation', () => {
  it('demands a direct video visual when the project has no animations', async () => {
    const fixture = hostFixture();
    const demandVideo = vi.fn(() => 'preparing' as const);
    const result = await prepareNativeFocusedWorking({
      ...fixture.options,
      demandVideo,
      captureSnapshot: async () => ({
        ...fixture.proof,
        project: {
          animations: {},
          stages: {
            room: {
              data: { nodes: [{ visual: { kind: 'video', video: { $ref: { id: 'clip' } } } }] },
            },
          },
        },
        localizedAssets: { clip: 'localized' },
      }),
    });
    try {
      expect(demandVideo).toHaveBeenCalledWith('localized');
      expect(fixture.invoke.mock.calls[0]![0].videoPlaceholders).toEqual({ clip: 'pending' });
      expect(result).toMatchObject({ status: 'prepared', pendingVideos: ['localized'] });
    } finally {
      await rm(fixture.invoke.mock.calls[0]![0].privateRoot, { recursive: true, force: true });
    }
  });
  it('builds once with the real video when an already-converted clip is confirmed in time', async () => {
    const fixture = hostFixture();
    let state: 'preparing' | 'ready' = 'preparing';
    const settleVideos = vi.fn(async () => {
      state = 'ready';
    });
    const result = await prepareNativeFocusedWorking({
      ...fixture.options,
      demandVideo: () => state,
      settleVideos,
      captureSnapshot: async () => ({
        ...fixture.proof,
        project: {
          animations: {
            loop: { data: { motions: [{ kind: 'video', video: { $ref: { id: 'clip' } } }] } },
          },
        },
        localizedAssets: { clip: 'localized' },
      }),
    });
    try {
      expect(settleVideos).toHaveBeenCalledExactlyOnceWith(['localized']);
      expect(fixture.invoke).toHaveBeenCalledOnce();
      expect(fixture.invoke.mock.calls[0]![0].videoPlaceholders).toEqual({});
      expect(result).toMatchObject({ status: 'prepared', pendingVideos: [] });
    } finally {
      await rm(fixture.invoke.mock.calls[0]![0].privateRoot, { recursive: true, force: true });
    }
  });
  it('uses the selected physical video while keeping logical placeholder identity', async () => {
    const fixture = hostFixture();
    const demandVideo = vi.fn(() => 'preparing' as const);
    const result = await prepareNativeFocusedWorking({
      ...fixture.options,
      demandVideo,
      captureSnapshot: async () => ({
        ...fixture.proof,
        project: {
          animations: {
            loop: { data: { motions: [{ kind: 'video', video: { $ref: { id: 'clip' } } }] } },
          },
        },
        localizedAssets: { clip: 'localized' },
      }),
    });
    try {
      expect(demandVideo).toHaveBeenCalledWith('localized');
      expect(fixture.invoke.mock.calls[0]![0].videoPlaceholders).toEqual({ clip: 'pending' });
      expect(result).toMatchObject({ status: 'prepared', pendingVideos: ['localized'] });
    } finally {
      await rm(fixture.invoke.mock.calls[0]![0].privateRoot, { recursive: true, force: true });
    }
  });

  it('registers resources only from the exact admitted working snapshot', async () => {
    const fixture = hostFixture();
    const prepared = await prepareNativeFocusedWorking(fixture.options);
    try {
      expect(prepared).toMatchObject({
        status: 'prepared',
        workingRevision: 3,
        resourceRevision: fixture.resourceRevision,
      });
      expect(fixture.capture).toHaveBeenCalledTimes(2);
      expect(fixture.invoke.mock.calls[0]![0].snapshot).toEqual(fixture.proof);
      expect(fixture.registration).toHaveBeenCalledTimes(1);
      expect(fixture.release).not.toHaveBeenCalled();
    } finally {
      await rm(fixture.invoke.mock.calls[0]![0].privateRoot, { recursive: true, force: true });
    }
  });

  it('does not register a host reply carrying the wrong admission proof', async () => {
    const fixture = hostFixture();
    fixture.invoke.mockImplementationOnce(async (payload) => ({
      ...fixture.reply(payload),
      admissionSourceRevision: 'xxh3-128:' + '4'.repeat(32),
    }));
    await expect(prepareNativeFocusedWorking(fixture.options)).rejects.toThrow(/identity mismatch/);
    expect(fixture.registration).not.toHaveBeenCalled();
    await expect(
      readFile(path.join(fixture.invoke.mock.calls[0]![0].privateRoot, 'request.json')),
    ).rejects.toMatchObject({ code: 'ENOENT' });
  });

  it('revokes registered resources if working evidence changes during registration', async () => {
    const fixture = hostFixture();
    fixture.capture.mockResolvedValueOnce(fixture.proof).mockResolvedValueOnce({
      ...fixture.proof,
      sourceRevision: 'xxh3-128:' + '5'.repeat(32),
    });
    try {
      await expect(prepareNativeFocusedWorking(fixture.options)).rejects.toThrow(
        /source evidence changed/,
      );
      expect(fixture.registration).toHaveBeenCalledTimes(1);
      expect(fixture.release).toHaveBeenCalledTimes(1);
    } finally {
      await rm(fixture.invoke.mock.calls[0]![0].privateRoot, { recursive: true, force: true });
    }
  });

  it('returns superseded and releases resources when a newer edit arrives during registration', async () => {
    const fixture = hostFixture();
    let revision = 3;
    fixture.registration.mockImplementationOnce(async () => {
      revision = 4;
      fixture.isCurrent.mockReturnValue(false);
      return { fetchPaths: {}, release: fixture.release };
    });
    await expect(
      prepareNativeFocusedWorking({
        ...fixture.options,
        isSupersededByEdit: () => revision > 3,
      }),
    ).resolves.toEqual({ status: 'superseded', workingRevision: 3, diagnostics: [] });
    expect(fixture.release).toHaveBeenCalledTimes(1);
  });

  it('does not treat a Project generation change as edit supersession', async () => {
    const fixture = hostFixture();
    fixture.invoke.mockImplementationOnce(async (payload) => {
      fixture.generation.mockReturnValue(2);
      fixture.isCurrent.mockReturnValue(false);
      return fixture.reply(payload);
    });
    await expect(
      prepareNativeFocusedWorking({
        ...fixture.options,
        isSupersededByEdit: () => true,
      }),
    ).rejects.toThrow(/superseded/);
    expect(fixture.registration).not.toHaveBeenCalled();
  });

  it('rejects a stale snapshot even when the session is current', async () => {
    const fixture = hostFixture();
    fixture.capture.mockResolvedValueOnce({ ...fixture.proof, workingRevision: 2 });
    await expect(prepareNativeFocusedWorking(fixture.options)).rejects.toThrow(
      /stale working revision/,
    );
  });

  it('rejects another preview generation before registering resources', async () => {
    const fixture = hostFixture();
    fixture.invoke.mockImplementationOnce(async (payload) => {
      fixture.generation.mockReturnValue(2);
      return fixture.reply(payload);
    });
    await expect(prepareNativeFocusedWorking(fixture.options)).rejects.toThrow(/superseded/);
    expect(fixture.registration).not.toHaveBeenCalled();
  });

  it('propagates cancellation signal into the active native host preparation', async () => {
    const fixture = hostFixture();
    const externalAbort = new AbortController();
    let observedAborted = false;
    fixture.invoke.mockImplementationOnce(async (_payload, invokeOptions) => {
      const signal = invokeOptions?.signal;
      expect(signal).toBeDefined();
      await new Promise<void>((resolve) => {
        signal?.addEventListener(
          'abort',
          () => {
            observedAborted = true;
            resolve();
          },
          { once: true },
        );
        externalAbort.abort();
      });
      throw new Error('Video preparation was cancelled.');
    });
    await expect(
      prepareNativeFocusedWorking({
        ...fixture.options,
        signal: externalAbort.signal,
      }),
    ).rejects.toThrow(/cancelled/);
    expect(observedAborted).toBe(true);
    expect(fixture.registration).not.toHaveBeenCalled();
  });
});

describe('native focused working transport admission', () => {
  it('admits Character profile axes and bounded speech without a new imperative command', () => {
    const request = {
      ...stageRequest,
      recordId: 'hero',
      subject: 'character',
      previewInputs: {
        characterId: 'hero',
        profileId: 'world',
        poseId: 'rest',
        expressionId: 'neutral',
        appearanceId: 'costume',
        idleId: 'idle',
        gestureId: 'wave',
        sampleTimeMs: 125,
        speechPreviewLevel: 0.5,
        framing: 'head',
      },
    };
    expect(nativeFocusedWorkingRequestSchema.safeParse(request).success).toBe(true);
    expect(
      nativeFocusedWorkingRequestSchema.safeParse({
        ...request,
        previewInputs: { ...request.previewInputs, framing: 'full' },
      }).success,
    ).toBe(true);
    expect(
      nativeFocusedWorkingRequestSchema.safeParse({
        ...request,
        previewInputs: { ...request.previewInputs, framing: 'waist' },
      }).success,
    ).toBe(false);
    expect(
      nativeFocusedWorkingRequestSchema.safeParse({
        ...request,
        previewInputs: { ...request.previewInputs, speechPreviewLevel: 1.01 },
      }).success,
    ).toBe(false);
    expect(
      nativeFocusedWorkingRequestSchema.safeParse({
        ...request,
        previewInputs: { ...request.previewInputs, profileId: undefined },
      }).success,
    ).toBe(false);
  });
  it('validates declarative Model audition inputs and their bounds', () => {
    const request = {
      ...stageRequest,
      subject: 'model',
      previewInputs: {
        sceneIndex: 0,
        sourceRevision: 'sha256:' + 'a'.repeat(64),
        sampleTimeMs: null,
        morphWeights: { smile: -0.25 },
        nodeVisibility: { hat: false },
        layers: [{ layer: 1, clip: 'idle', mode: 'additive', weight: 0.5, fadeMs: 250 }],
      },
    };
    expect(nativeFocusedWorkingRequestSchema.safeParse(request).success).toBe(true);
    expect(
      nativeFocusedWorkingRequestSchema.safeParse({
        ...request,
        previewInputs: { ...request.previewInputs, morphWeights: { smile: 5 } },
      }).success,
    ).toBe(false);
    expect(
      nativeFocusedWorkingRequestSchema.safeParse({
        ...request,
        previewInputs: { ...request.previewInputs, layers: [{ layer: 8, clip: 'idle' }] },
      }).success,
    ).toBe(false);
    expect(
      nativeFocusedWorkingRequestSchema.safeParse({
        ...request,
        previewInputs: {
          ...request.previewInputs,
          layers: [{ layer: 0, clip: 'idle', fadeMs: 10001 }],
        },
      }).success,
    ).toBe(false);
  });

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

  it('admits bounded transient humanoid audition fields only for spatial subjects', () => {
    const request = {
      ...stageRequest,
      subject: 'model',
      previewInputs: {
        sceneIndex: 0,
        sourceRevision: 'sha256:' + 'a'.repeat(64),
        sampleTimeMs: 125,
        expressionWeights: { happy: 0.5, blink: 1 },
        externalVrma: { assetId: 'walk', clip: 'Walk' },
        springBonePreview: 'live',
      },
    };
    expect(nativeFocusedWorkingRequestSchema.safeParse(request).success).toBe(true);
    for (const patch of [
      { expressionWeights: { happy: -0.1 } },
      { expressionWeights: { happy: 1.1 } },
      { expressionWeights: { happy: Infinity } },
      { externalVrma: { assetId: 'walk', clip: '' } },
      { externalVrma: { assetId: 'walk', clip: 'Walk', extra: true } },
      { clipIndex: 0 },
      { layers: [] },
      { springBonePreview: 'automatic' },
    ]) {
      expect(
        nativeFocusedWorkingRequestSchema.safeParse({
          ...request,
          previewInputs: { ...request.previewInputs, ...patch },
        }).success,
      ).toBe(false);
    }
    expect(
      nativeFocusedWorkingRequestSchema.safeParse({
        ...stageRequest,
        previewInputs: { springBonePreview: 'neutral' },
      }).success,
    ).toBe(true);
    expect(
      nativeFocusedWorkingRequestSchema.safeParse({
        ...stageRequest,
        previewInputs: { expressionWeights: { happy: 1 } },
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
    const inline = { ...reply, inlineStageOrigin: { room: 'hall', local: 'layered' } };
    expect(nativeFocusedWorkingPreparationSchema.safeParse(inline).success).toBe(false);
    expect(
      nativeFocusedWorkingPreparationSchema.safeParse({ ...inline, owners: ['rooms/hall'] })
        .success,
    ).toBe(true);
    expect(
      nativeFocusedWorkingPreparationSchema.safeParse({ ...reply, graphGeneration: null }).success,
    ).toBe(false);
    expect(
      nativeFocusedWorkingPreparationSchema.safeParse({ ...reply, sourceRevisions: {} }).success,
    ).toBe(false);
  });
});

const addon = process.env.NOVELTEA_AUTHORING_NODE_ADDON;
const cli = process.env.NOVELTEA_CLI;
const preparationWitness = process.env.NOVELTEA_FOCUSED_PREPARATION_CERTIFY;
describe.skipIf(!preparationWitness)('native pseudo-localization differential witness', () => {
  it('preserves markup, named message keys and displayed cue boundaries', () => {
    const texts = [
      '',
      'ABCDEFGHIJKLMNOPQRSTUVWXYZ abcdefghijklmnopqrstuvwxyz',
      'Hello {name}! <em>traveler</em> &amp; [shake]Hi[/shake] [[literal:id]]',
      'Ångström 日本語 🌸 Open {door-id} &x; &#123; &#xFACE; {{literal}}',
      '< 2 [123] [tag=color] [tag with args] {bad name} [a\nword]',
      '[b]A\u0301e[/b] [icon=coin] {{x}} {name} 👨‍👩‍👧',
      '[\u3000shake\u00a0] <\u2000em> {x_y} &#XAB;',
    ];
    const namedSources = { greeting: 'Welcome, {name}!' };
    const rml =
      '<rml><head></head><body><nt-tr>Hello <em>traveler</em> &amp; friend.</nt-tr>' +
      '<NT-TR key="greeting" arg-name="{{ score > 0 and \'Ada\' or \'Lin\' }}" / >' +
      '<nt-tr key="unknown"/><nt-tr key="greeting">ignored</nt-tr></body></rml>';
    const project = {
      localization: {
        messages: { greeting: { kind: 'named', key: 'greeting', source: namedSources.greeting } },
      },
    } as unknown as AuthoringProject;
    const result = spawnSync(path.resolve(preparationWitness!), ['--pseudo-witness'], {
      input: JSON.stringify({ texts, rml, namedSources }),
      encoding: 'utf8',
    });
    expect(result.status, result.stderr).toBe(0);
    expect(JSON.parse(result.stdout)).toEqual({
      texts: texts.map((text) => ({
        text: pseudoLocalizeText(text).text,
        plain: pseudoLocalizedBoundaries(text, 'plain'),
        activeText: pseudoLocalizedBoundaries(text, 'active-text'),
      })),
      rml: pseudoLocalizeRmlMessages(project, rml),
    });
  });
});
describe.skipIf(!addon || !cli)('real native host and pinned editor transport', () => {
  it('prepares an interactive Text Style card and a closed-domain Composition choice', async () => {
    const root = await mkdtemp(path.join(tmpdir(), 'noveltea-focused-style-'));
    const server = new EnginePreviewServer();
    let bridge: NativeAuthoringSessionBridge | undefined;
    try {
      await cp(path.resolve(process.cwd(), '../tests/projects/spatial-reference-a'), root, {
        recursive: true,
        filter: (file) => !file.split(path.sep).includes('.noveltea'),
      });
      await writeFile(
        path.join(root, 'typography.yaml'),
        `fontFamilies: {}
styles:
  normal: {size: 24}
  accent: {size: 48}
  unrelated: {size: 72}
`,
      );
      await writeFile(
        path.join(root, 'records/compositions/caption.yaml'),
        `id: caption
label: Caption
data:
  inputs:
    appearance:
      type: text-style
      allowedStyles: [normal, accent]
      default: {kind: text-style, id: normal}
  nodes:
    - id: label
      text:
        content: Caption
        bounds: {x: 0, "y": 0, width: 300, height: 100}
        style: normal
      bindings: {text.style: appearance}
`,
      );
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
      await working.open('focused-style');
      const revision = working.workingRevision()!;
      server.setProjectFilePath(path.join(root, 'project.yaml'), 'focused-style');
      const prepare = (request: NativeFocusedWorkingRequest) =>
        prepareNativeFocusedWorking({
          projectSessionId: 'focused-style',
          projectRoot: root,
          expectedWorkingRevision: revision,
          request,
          shaderVariant: 'essl-300',
          previewServer: server,
          captureSnapshot: () => working.prepareFocusedWorking(revision, request),
          isCurrent: () => working.workingRevision() === revision,
        });
      const cardRequest = {
        ...stageRequest,
        subject: 'text-style',
        recordId: 'accent',
        previewInputs: { sampleTimeMs: 250, sampleText: '[b]Sample[/b]' },
      } as const;
      const card = await prepare(cardRequest);
      expect(card.status, JSON.stringify(card.diagnostics)).toBe('prepared');
      if (card.status !== 'prepared') throw new Error('Expected Text Style card.');
      expect(card.document.kind).toBe('text-style-preview');
      expect(card.document.data).toMatchObject({
        schema: 'noveltea.stage-preview',
        sampleTimeMs: 250,
        typography: { styles: { accent: { size: 48 } } },
        stages: [{ id: 'accent' }],
      });
      expect(
        (
          await prepare({
            ...cardRequest,
            previewInputs: { sampleTimeMs: 250, sampleText: '[wait]' },
          })
        ).status,
      ).toBe('blocked');
      const paced = await prepare({
        ...cardRequest,
        previewInputs: {
          sampleTimeMs: 0,
          sampleText: 'First[wait] second[pause 200ms lock][page]Third',
          playback: true,
        },
      });
      expect(paced.status, JSON.stringify(paced.diagnostics)).toBe('prepared');
      if (paced.status !== 'prepared') throw new Error('Expected paced Text Style card.');
      expect(paced.document.data).toMatchObject({ textStylePlayback: true, sampleTimeMs: 0 });
      const compositionRequest = {
        ...stageRequest,
        subject: 'composition',
        recordId: 'caption',
        previewInputs: {
          sampleTimeMs: 250,
          space: 'canvas-2d',
          testInputs: {
            appearance: { kind: 'text-style', id: 'accent' },
          },
        },
      } satisfies NativeFocusedWorkingRequest;
      const composition = await prepare(compositionRequest);
      expect(composition.status, JSON.stringify(composition.diagnostics)).toBe('prepared');
      if (composition.status !== 'prepared') throw new Error('Expected Composition document.');
      expect(composition.document.data).toMatchObject({
        compositionContext: {
          inputs: {
            appearance: { kind: 'text-style', id: 'accent' },
          },
        },
      });
      expect(
        (
          await prepare({
            ...compositionRequest,
            previewInputs: {
              ...compositionRequest.previewInputs,
              testInputs: { appearance: { kind: 'text-style', id: 'unrelated' } },
            },
          })
        ).status,
      ).toBe('blocked');
    } finally {
      await bridge?.closeAndWait();
      await server.stop();
      await rm(root, { recursive: true, force: true });
    }
  }, 120_000);
  it('prepares an unsaved Room and explicit Stage mounts through the same native working host', async () => {
    const root = await mkdtemp(path.join(tmpdir(), 'noveltea-focused-room-'));
    let bridge: NativeAuthoringSessionBridge | undefined;
    const server = new EnginePreviewServer();
    try {
      await cp(path.resolve(process.cwd(), '../tests/projects/spatial-reference-a'), root, {
        recursive: true,
        filter: (file) => !file.split(path.sep).includes('.noveltea'),
      });
      const source = path.join(root, 'records/rooms/hall.yaml');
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
      await working.open('focused-room');
      const edited = await working.applyAction(
        [{ op: 'replace', path: '/rooms/hall/data/displayName', value: 'Unsaved Room display' }],
        [],
      );
      expect(edited.accepted, edited.error).toBe(true);
      const revision = edited.workingRevision;
      server.setProjectFilePath(path.join(root, 'project.yaml'), 'focused-room');
      const request = {
        subject: 'room',
        recordId: 'hall',
        locale: PSEUDO_PREVIEW_LOCALE,
        displayPreference: { mode: 'project' },
        previewInputs: {},
      } satisfies NativeFocusedWorkingRequest;
      const result = await prepareNativeFocusedWorking({
        projectSessionId: 'focused-room',
        projectRoot: root,
        expectedWorkingRevision: revision,
        request,
        shaderVariant: 'essl-300',
        previewServer: server,
        captureSnapshot: () => working.prepareFocusedWorking(revision, request),
        isCurrent: () => working.workingRevision() === revision,
      });
      expect(result.status, JSON.stringify(result.diagnostics)).toBe('prepared');
      if (result.status !== 'prepared') throw new Error('Expected native Room document.');
      const document = roomPreviewDocumentSchema.parse(result.document.data);
      expect(document.room.displayName).toBe(pseudoLocalizeText('Unsaved Room display').text);
      expect(document.spatial?.mounts).toEqual([{ slotId: 'canvas', stageId: 'layered' }]);
      expect(result.document.data).not.toHaveProperty('staticProject');
      expect(
        projectNativeManifest(
          transportPinnedFocusedDocument(result.document, result.fetchPaths, {
            projectInstanceId: 'renderer-room',
            projectRevision: 7,
            inputRevision: 'sha256:' + 'a'.repeat(64),
          }).resources,
        ),
      ).toEqual(result.document.resources);
      expect(await readFile(source, 'utf8')).toBe(saved);
    } finally {
      await bridge?.closeAndWait();
      await server.stop();
      await rm(root, { recursive: true, force: true });
    }
  }, 120_000);
  it.each([false, true])(
    'prepares the acknowledged unsaved working Stage with a direct video (shared Animation %s)',
    async (shared) => {
      const root = await mkdtemp(path.join(tmpdir(), 'noveltea-focused-host-'));
      const server = new EnginePreviewServer();
      const priorPreviewRoot = process.env.NOVELTEA_ENGINE_PREVIEW_ROOT;
      let bridge: NativeAuthoringSessionBridge | undefined;
      try {
        await cp(path.resolve(process.cwd(), '../tests/projects/spatial-reference-a'), root, {
          recursive: true,
          filter: (file) => !file.split(path.sep).includes('.noveltea'),
        });
        const source = path.join(root, 'records/stages/layered.yaml');
        for (const file of [
          'records/assets/opaque-colors.yaml',
          ...(shared ? ['records/animations/opaque-color-loop.yaml'] : []),
          'assets/video/opaque-colors.mp4',
        ]) {
          await cp(path.resolve('../tests/projects/feature-lab', file), path.join(root, file));
        }
        const saved =
          (await readFile(source, 'utf8')) +
          `
${shared ? '    - id: movie\n      bounds: {x: 10, "y": 20, width: 312, height: 203}\n      visual: {kind: animation, animation: opaque-color-loop, motionId: null, playback: null}' : ''}
`;
        await writeFile(source, saved);
        process.env.NOVELTEA_ENGINE_PREVIEW_ROOT = root;

        await writeFile(path.join(root, 'index.html'), '<!doctype html>');
        server.setProjectFilePath(path.join(root, 'project.yaml'), 'focused-working');
        const session = await server.getSession();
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
        const nodePath = '/stages/layered/data/nodes/' + (shared ? 3 : 2);
        const placement = {
          id: 'direct-movie',
          bounds: { x: 20, y: 30, width: 200, height: 120 },
          visual: {
            kind: 'video',
            video: { $ref: { collection: 'assets', id: 'opaque-colors' } },
            startMs: 0,
            endMs: null,
            autoplay: true,
            speed: 1,
            loop: true,
          },
        };
        const edited = await working.applyAction(
          [{ op: 'add', path: nodePath, value: placement }],
          [{ op: 'remove', path: nodePath }],
        );
        expect(edited.accepted, edited.error).toBe(true);
        expect((await working.undo()).accepted).toBe(true);
        const redone = await working.redo();
        expect(redone.accepted, redone.error).toBe(true);
        const revision = redone.workingRevision;
        const prepare = (state: 'preparing' | 'failed' | 'ready') =>
          prepareNativeFocusedWorking({
            demandVideo: () => state,
            projectSessionId: 'focused-working',
            projectRoot: root,
            expectedWorkingRevision: revision,
            request: stageRequest,
            shaderVariant: 'essl-300',
            previewServer: server,
            captureSnapshot: () => working.prepareFocusedWorking(revision, stageRequest),
            isCurrent: () => working.workingRevision() === revision,
          });
        const result = await prepare('preparing');
        expect(result.status, JSON.stringify(result.diagnostics)).toBe('prepared');
        expect(result).toMatchObject({ pendingVideos: ['opaque-colors'] });
        if (result.status !== 'prepared') throw new Error('Expected native focused document.');
        expect(result.document.data).toMatchObject({ sampleTimeMs: null });
        expect(result.document.data).not.toHaveProperty('localization');
        expect(result.document.resources.length).toBeGreaterThan(0);
        const document = transportPinnedFocusedDocument(result.document, result.fetchPaths, {
          projectInstanceId: 'renderer-project',
          projectRevision: 7,
          inputRevision: 'sha256:' + '9'.repeat(64),
        });
        expect(document.revision).toBe(result.document.revision);
        expect(document.resourceRevision).toBe(result.resourceRevision);
        expect(projectNativeManifest(document.resources)).toEqual(result.document.resources);
        const red = document.resources.find((entry) => entry.resourceId === 'asset:red');
        expect(red?.pinnedFetchPath).toMatch(/^__focused-prepared\//);
        const response = await fetch(
          `${session.origin}/project-assets/${red!.pinnedFetchPath}?sessionToken=${session.sessionToken}`,
        );
        expect(response.status).toBe(200);
        expect(Buffer.from(await response.arrayBuffer())).toEqual(
          await readFile(path.join(root, 'assets/images/red.png')),
        );
        const placeholder = document.resources.find(
          (entry) => entry.resourceId === 'asset:opaque-colors',
        );
        expect(placeholder?.kind).toBe('image');
        const picture = await fetch(
          `${session.origin}/project-assets/${placeholder!.pinnedFetchPath}?sessionToken=${session.sessionToken}`,
        );
        expect(
          Buffer.from(await picture.arrayBuffer())
            .subarray(1, 4)
            .toString(),
        ).toBe('PNG');
        const failed = await prepare('failed');
        expect(failed).toMatchObject({ failedVideos: ['opaque-colors'], pendingVideos: [] });
        if (failed.status !== 'prepared') throw new Error('Expected failed picture.');
        expect(failed.resourceRevision).not.toBe(result.resourceRevision);
        if (process.env.NOVELTEA_FFMPEG) {
          const ready = await prepare('ready');
          if (ready.status !== 'prepared') throw new Error(JSON.stringify(ready.diagnostics));
          expect(
            ready.document.resources.some((entry) => entry.sourceKind === 'prepared-media'),
          ).toBe(true);
          const expected = (kind: string) =>
            expect.arrayContaining([
              expect.objectContaining({
                id: 'layered',
                nodes: expect.arrayContaining([
                  expect.objectContaining({
                    id: 'direct-movie',
                    bounds: { x: 20, y: 30, width: 200, height: 120 },
                    visual: expect.objectContaining({ kind }),
                  }),
                ]),
              }),
            ]);
          expect(result.document.data.stages).toEqual(expected('image'));
          expect(ready.document.data.stages).toEqual(expected('video'));
          if (!shared) expect(ready.document.data.animations).toEqual([]);
        }
        expect(await readFile(source, 'utf8')).toBe(saved);
        const written = await working.saveOwners(['stages/layered']);
        expect(written.accepted, written.error).toBe(true);
        await working.open('focused-working');
        const reopened = await working.prepareFocusedWorking(
          working.workingRevision()!,
          stageRequest,
        );
        expect(reopened.project?.stages).toMatchObject({
          layered: {
            data: {
              nodes: expect.arrayContaining([
                expect.objectContaining({
                  id: placement.id,
                  visual: placement.visual,
                  bounds: placement.bounds,
                }),
              ]),
            },
          },
        });
      } finally {
        await bridge?.closeAndWait();
        await server.stop();
        if (priorPreviewRoot === undefined) delete process.env.NOVELTEA_ENGINE_PREVIEW_ROOT;
        else process.env.NOVELTEA_ENGINE_PREVIEW_ROOT = priorPreviewRoot;
        await rm(root, { recursive: true, force: true });
      }
    },
    120_000,
  );

  it('materializes pseudo-localized RML from the unsaved working Layout', async () => {
    const root = await mkdtemp(path.join(tmpdir(), 'noveltea-focused-pseudo-'));
    let bridge: NativeAuthoringSessionBridge | undefined;
    const server = new EnginePreviewServer();
    try {
      await cp(path.resolve(process.cwd(), '../tests/projects/spatial-reference-b'), root, {
        recursive: true,
        filter: (file) => !file.split(path.sep).includes('.noveltea'),
      });
      const source = path.join(root, 'records/layouts/monitor/layout.rml');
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
      await working.open('focused-pseudo');
      const rml =
        '<rml><head></head><body><nt-tr>Hello <em>traveler</em> &amp; friend.</nt-tr></body></rml>';
      const edited = await working.stageTextSource('records/layouts/monitor/layout.rml', rml);
      expect(edited.accepted, edited.error).toBe(true);
      const revision = edited.snapshot.workingRevision;
      server.setProjectFilePath(path.join(root, 'project.yaml'), 'focused-pseudo');
      const request = {
        subject: 'layout',
        recordId: 'monitor',
        locale: PSEUDO_PREVIEW_LOCALE,
        displayPreference: { mode: 'project' },
        previewInputs: {},
      } satisfies NativeFocusedWorkingRequest;
      const result = await prepareNativeFocusedWorking({
        projectSessionId: 'focused-pseudo',
        projectRoot: root,
        expectedWorkingRevision: revision,
        request,
        shaderVariant: 'essl-300',
        previewServer: server,
        captureSnapshot: () => working.prepareFocusedWorking(revision, request),
        isCurrent: () => working.workingRevision() === revision,
      });
      expect(result.status, JSON.stringify(result.diagnostics)).toBe('prepared');
      if (result.status !== 'prepared') throw new Error('Expected native pseudo preview.');
      expect(result.document.data).toMatchObject({
        rml: {
          kind: 'inline',
          text: pseudoLocalizeRmlMessages(
            {
              localization: { messages: {} },
            } as unknown as AuthoringProject,
            rml,
          ),
        },
      });
      expect(await readFile(source, 'utf8')).toBe(saved);
    } finally {
      await bridge?.closeAndWait();
      await server.stop();
      await rm(root, { recursive: true, force: true });
    }
  }, 120_000);
});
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
