import { describe, expect, it, vi } from 'vite-plus/test';
import { NativeEditorSessionController } from '../../main/services/native-editor-session-controller';

const SESSION = 'native-test-readiness-session';

function fixture() {
  let revision = 7;
  const bridge = { close: vi.fn(), onFailure: vi.fn(() => () => {}) };
  const projection = {
    status: 'ok',
    workingRevision: 7,
    semanticValid: true,
    entrypointConfigured: true,
  };
  const working = {
    snapshot: vi.fn(() => ({ workingRevision: revision })),
    workingRevision: () => revision,
    prepareCompleteWorking: vi.fn(),
    validateWorking: vi.fn(async () => ({
      semanticValid: true,
      entrypointConfigured: true,
      diagnostics: [],
    })),
    workingValidationProjection: vi.fn(async () => projection),
    locateWorkingDiagnostics: vi.fn(async () => []),
  };
  const controller = new NativeEditorSessionController(
    {
      requireActiveProjectRoot: () => '/native-test-project',
      isCurrent: (id) => id === SESSION,
    },
    bridge,
    working as unknown as ConstructorParameters<typeof NativeEditorSessionController>[2],
  );
  const ready = { status: 'complete', projection, ack: { testResult: { status: 'ready' } } };
  const requestTest = vi.fn(async (_prepare: unknown, _test: unknown) => ready);
  const fence = vi.fn(async () => {});
  Object.assign(controller, {
    activeId: SESSION,
    validationWorker: { requestTest, close: vi.fn() },
    reconcileValidationSources: vi.fn(async () => revision),
    fenceValidationObservation: fence,
  });
  return {
    controller,
    working,
    requestTest,
    fence,
    ready,
    setRevision: (next: number) => {
      revision = next;
    },
  };
}

describe('native Test readiness, from revision-pinned editor session authority', () => {
  it('uses the retained worker without demanding a complete working Project', async () => {
    const test = fixture();
    await expect(test.controller.testReadiness(SESSION, 7, 'smoke')).resolves.toEqual({
      runnable: true,
      reason: 'runnable',
      diagnostics: [],
    });
    expect(test.working.prepareCompleteWorking).not.toHaveBeenCalled();
    expect(test.requestTest).toHaveBeenCalledWith(expect.any(Function), {
      testId: 'smoke',
      execute: false,
    });
  });

  it('rejects obsolete revisions before dispatch', async () => {
    const test = fixture();
    await expect(test.controller.testReadiness(SESSION, 6, 'smoke')).rejects.toThrow(
      'Stale native Test readiness revision.',
    );
    expect(test.requestTest).not.toHaveBeenCalled();
  });

  it('joins compatible in-flight requests but never caches a completed operation', async () => {
    const test = fixture();
    let release!: () => void;
    test.requestTest.mockImplementationOnce(
      () =>
        new Promise((resolve) => {
          release = () => resolve(test.ready);
        }),
    );
    const first = test.controller.testReadiness(SESSION, 7, 'smoke');
    await vi.waitFor(() => expect(test.requestTest).toHaveBeenCalledOnce());
    const joined = test.controller.testReadiness(SESSION, 7, 'smoke');
    release();
    expect(await first).toEqual(await joined);
    expect(test.requestTest).toHaveBeenCalledOnce();
    await test.controller.testReadiness(SESSION, 7, 'smoke');
    expect(test.requestTest).toHaveBeenCalledTimes(2);
  });

  it('rejects a response invalidated while the native operation is active', async () => {
    const test = fixture();
    let release!: () => void;
    test.requestTest.mockImplementationOnce(
      () =>
        new Promise((resolve) => {
          release = () => resolve(test.ready);
        }),
    );
    const pending = test.controller.testReadiness(SESSION, 7, 'smoke');
    await vi.waitFor(() => expect(test.requestTest).toHaveBeenCalledOnce());
    test.setRevision(8);
    release();
    await expect(pending).rejects.toThrow('superseded');
  });

  it('rejects a result invalidated at its final physical publication fence', async () => {
    const test = fixture();
    test.fence.mockImplementationOnce(async () => {});
    test.fence.mockImplementationOnce(async () => {});
    test.fence.mockImplementationOnce(async () => {
      test.setRevision(8);
    });
    await expect(test.controller.testReadiness(SESSION, 7, 'smoke')).rejects.toThrow('superseded');
  });
});
