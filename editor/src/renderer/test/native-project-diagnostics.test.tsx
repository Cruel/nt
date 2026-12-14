import { act, renderHook, waitFor } from '@testing-library/react';
import { afterEach, describe, expect, it, vi } from 'vite-plus/test';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { toJsonValue } from '../project/json-value';
import { useProjectStore } from '../project/project-store';
import { useCommandStore } from '../commands/command-store';
import {
  installNativeValidationFixture,
  nativeValidationReply,
} from '../test-support/native-validation-fixture';
import type { NativeProjectValidationResponse, ToolDiagnostic } from '../../shared/editor-tooling';
import {
  currentNativeProjectDiagnostics,
  currentNativeValidationStatus,
  nativeProjectDiagnosticsSettled,
  nativeProjectDiagnosticsReady,
  refreshNativeProjectDiagnostics,
  useNativeProjectDiagnostics,
  useNativeFlowPrediction,
  useNativeValidationChecking,
  beginExplicitNativeValidation,
  failNativeProjectValidation,
} from '../project/native-project-diagnostics';

const session = '72ed9703-dfa9-4cb1-a68b-f7fdc13ae938';

afterEach(() => {
  useProjectStore.getState().clearProject();
  useCommandStore.getState().resetCommandHistory();
  vi.restoreAllMocks();
});

describe('native validation findings during edits', () => {
  it('requests prediction only while demanded and fences the reply to the acknowledged revision', async () => {
    const project = toJsonValue(createAuthoringProject());
    useProjectStore.getState().loadProjectDocument({
      document: project,
      savedDocument: project,
      projectPath: '/tmp/prediction-validation',
      projectFilePath: '/tmp/prediction-validation/project.yaml',
      projectSessionId: session,
      nativeSession: true,
    });
    useCommandStore.getState().enableNativeCommandMode(0);
    const projection = useProjectStore.getState().projectRevision;
    const prediction = {
      derived: true,
      readOnly: true,
      slices: [],
      supplementalHints: [],
    } as const;
    let finish!: (reply: NativeProjectValidationResponse) => void;
    const validate = vi
      .fn()
      .mockImplementationOnce(
        () =>
          new Promise<NativeProjectValidationResponse>((resolve) => {
            finish = resolve;
          }),
      )
      .mockResolvedValueOnce(
        nativeValidationReply(session, 0, projection, {
          prediction: { ...prediction, slices: [], supplementalHints: [] },
        }),
      );
    installNativeValidationFixture(validate);
    const diagnostics = renderHook(() => useNativeProjectDiagnostics());
    await waitFor(() => expect(validate).toHaveBeenCalledTimes(1));
    const panel = renderHook(() => useNativeFlowPrediction());
    try {
      expect(panel.result.current).toBeNull();
      expect(validate).toHaveBeenCalledTimes(1);
      await act(async () => {
        finish(nativeValidationReply(session, 0, projection));
      });
      await waitFor(() => expect(panel.result.current).toEqual(prediction));
      expect(validate).toHaveBeenCalledTimes(2);
      expect(validate).toHaveBeenLastCalledWith(session, 0, false, projection, undefined, true);
      act(() => {
        useCommandStore.setState({ nativeWorkingRevision: null });
      });
      expect(panel.result.current).toBeNull();
    } finally {
      panel.unmount();
      diagnostics.unmount();
    }
  });

  it('settles an admission failure without trusting it for another Project or projection', async () => {
    const project = toJsonValue(createAuthoringProject());
    useProjectStore.getState().loadProjectDocument({
      document: project,
      savedDocument: project,
      projectPath: '/tmp/unavailable-validation',
      projectFilePath: '/tmp/unavailable-validation/project.yaml',
      projectSessionId: session,
      nativeSession: true,
    });
    useCommandStore.getState().enableNativeCommandMode(0);
    useCommandStore.setState({ nativeWorkingRevision: null });
    failNativeProjectValidation('Native admission failed');
    expect(currentNativeValidationStatus()).toBe('failed');
    expect(nativeProjectDiagnosticsSettled()).toBe(true);
    expect(nativeProjectDiagnosticsReady()).toBe(false);
    expect(currentNativeProjectDiagnostics()[0]?.message).toBe('Native admission failed');
    useProjectStore.getState().clearProject();
    expect(currentNativeValidationStatus()).toBe('superseded');
    expect(currentNativeProjectDiagnostics()).toEqual([]);
  });

  it('retains complete findings when the main process acknowledges their identity', async () => {
    const project = toJsonValue(createAuthoringProject());
    useProjectStore.getState().loadProjectDocument({
      document: project,
      savedDocument: project,
      projectPath: '/tmp/retained-validation',
      projectFilePath: '/tmp/retained-validation/project.yaml',
      projectSessionId: session,
      nativeSession: true,
    });
    useCommandStore.getState().enableNativeCommandMode(0);
    const projection = useProjectStore.getState().projectRevision;
    const findings: ToolDiagnostic[] = [
      {
        code: 'font.gap',
        path: '/text',
        severity: 'error',
        message: 'Missing glyph',
      },
    ];
    const validate = vi
      .fn()
      .mockResolvedValueOnce(
        nativeValidationReply(session, 0, projection, {
          diagnosticsId: 'batch-1',
          diagnostics: findings,
        }),
      )
      .mockResolvedValueOnce(
        nativeValidationReply(session, 0, projection, {
          diagnosticsId: 'batch-1',
          diagnosticsUnchanged: true,
          diagnostics: [],
        }),
      )
      .mockResolvedValueOnce(
        nativeValidationReply(session, 0, projection, {
          diagnosticsId: 'unknown',
          diagnosticsUnchanged: true,
          diagnostics: [],
        }),
      );
    installNativeValidationFixture(validate);
    const { result, unmount } = renderHook(() => useNativeProjectDiagnostics());
    try {
      await waitFor(() => expect(nativeProjectDiagnosticsReady()).toBe(true));
      const first = result.current;
      expect(first).toEqual([{ ...findings[0], observedAgainst: 'working' }]);
      await act(async () => {
        await refreshNativeProjectDiagnostics(true);
      });
      expect(validate).toHaveBeenLastCalledWith(session, 0, true, projection, 'batch-1');
      expect(result.current).toBe(first);
      expect(nativeProjectDiagnosticsReady()).toBe(true);
      await act(async () => {
        await refreshNativeProjectDiagnostics(true);
      });
      expect(currentNativeValidationStatus()).toBe('failed');
      expect(result.current[0]?.message).toContain('diagnostic identity mismatch');
    } finally {
      unmount();
    }
  });

  it('publishes acknowledged Stage 1, retains only old downstream findings, and checks quietly', async () => {
    const project = toJsonValue(createAuthoringProject());
    useProjectStore.getState().loadProjectDocument({
      document: project,
      savedDocument: project,
      projectPath: '/tmp/progressive-validation',
      projectFilePath: '/tmp/progressive-validation/project.yaml',
      projectSessionId: session,
      nativeSession: true,
    });
    useCommandStore.getState().enableNativeCommandMode(0);
    const projection = useProjectStore.getState().projectRevision;
    const stage1: ToolDiagnostic = {
      severity: 'info',
      code: 'authoring.interaction.selector-conditional',
      path: '/interactions/x',
      message: 'Conditional selector',
    };
    const downstream: ToolDiagnostic = {
      severity: 'error',
      code: 'rich_text.invalid_tag',
      path: '/rooms/a',
      message: 'Old invalid tag',
    };
    const nextStage1: ToolDiagnostic = {
      severity: 'warning',
      code: 'room.warning',
      path: '/rooms/b',
      message: 'New Stage 1',
    };
    let publish!: (reply: NativeProjectValidationResponse) => void;
    vi.mocked(window.noveltea.onNativeProjectValidation).mockImplementation((callback) => {
      publish = callback;
      return () => {};
    });
    let finish!: (reply: NativeProjectValidationResponse) => void;
    const validate = vi.fn(
      () =>
        new Promise<NativeProjectValidationResponse>((resolve) => {
          finish = resolve;
        }),
    );
    installNativeValidationFixture(validate);
    vi.useFakeTimers();
    const { result, unmount } = renderHook(() => ({
      diagnostics: useNativeProjectDiagnostics(),
      checking: useNativeValidationChecking(),
    }));
    const reply = (revision: number, overrides: Partial<NativeProjectValidationResponse>) =>
      nativeValidationReply(session, revision, projection, overrides);
    try {
      await act(async () => {});
      act(() =>
        publish(
          reply(0, { validationStatus: 'pending', projectionId: null, diagnostics: [stage1] }),
        ),
      );
      expect(result.current.diagnostics).toEqual([{ ...stage1, observedAgainst: 'working' }]);
      expect(nativeProjectDiagnosticsSettled()).toBe(false);
      expect(nativeProjectDiagnosticsReady()).toBe(false);
      await act(async () => finish(reply(0, { diagnostics: [stage1, downstream] })));
      expect(nativeProjectDiagnosticsReady()).toBe(true);
      expect(nativeProjectDiagnosticsSettled()).toBe(true);
      act(() => useCommandStore.setState({ nativeMutationPending: true }));
      expect(result.current.checking).toBe(false);
      act(() =>
        useCommandStore.setState({ nativeMutationPending: false, nativeWorkingRevision: 1 }),
      );
      await act(async () => {});
      act(() => {
        publish(
          reply(1, {
            validationStatus: 'pending',
            projectSessionId: 'other-session',
            diagnostics: [nextStage1],
          }),
        );
        publish(
          reply(1, {
            validationStatus: 'pending',
            projectionRevision: projection + 1,
            diagnostics: [nextStage1],
          }),
        );
        publish(reply(0, { validationStatus: 'pending', diagnostics: [nextStage1] }));
      });
      expect(result.current.diagnostics.map((entry) => entry.code)).toEqual([
        stage1.code,
        downstream.code,
      ]);
      act(() =>
        publish(
          reply(1, { validationStatus: 'pending', projectionId: null, diagnostics: [nextStage1] }),
        ),
      );
      expect(result.current.diagnostics.map((entry) => entry.code)).toEqual([
        nextStage1.code,
        downstream.code,
      ]);
      act(() => {
        vi.advanceTimersByTime(250);
      });
      expect(result.current.checking).toBe(false);
      act(() => publish(reply(1, { validationStatus: 'pending', diagnostics: [nextStage1] })));
      act(() => {
        vi.advanceTimersByTime(399);
      });
      expect(result.current.checking).toBe(false);
      act(() => {
        vi.advanceTimersByTime(1);
      });
      expect(result.current.checking).toBe(true);
      await act(async () =>
        finish(
          reply(1, {
            validationStatus: 'skipped-stage1',
            semanticValid: false,
            diagnostics: [nextStage1],
          }),
        ),
      );
      expect(result.current.checking).toBe(false);
      expect(result.current.diagnostics.map((entry) => entry.code)).toEqual([nextStage1.code]);
      expect(currentNativeValidationStatus()).toBe('skipped-stage1');
      expect(nativeProjectDiagnosticsSettled()).toBe(true);
      expect(nativeProjectDiagnosticsReady()).toBe(false);
      act(() => useCommandStore.setState({ nativeWorkingRevision: 2 }));
      await act(async () => {});
      act(() => publish(reply(2, { validationStatus: 'pending', diagnostics: [] })));
      act(() => {
        vi.advanceTimersByTime(100);
      });
      await act(async () => finish(reply(2, { diagnostics: [downstream] })));
      act(() => {
        vi.advanceTimersByTime(500);
      });
      expect(result.current.checking).toBe(false);
      expect(nativeProjectDiagnosticsReady()).toBe(true);
      act(() => useCommandStore.setState({ nativeWorkingRevision: 3 }));
      await act(async () => {});
      act(() => publish(reply(3, { validationStatus: 'pending', diagnostics: [] })));
      expect(result.current.diagnostics.map((entry) => entry.code)).toEqual([downstream.code]);
      await act(async () =>
        finish(reply(3, { validationStatus: 'failed', diagnostics: [nextStage1] })),
      );
      expect(result.current.diagnostics.map((entry) => entry.code)).toEqual([nextStage1.code]);
      expect(nativeProjectDiagnosticsSettled()).toBe(true);
      expect(nativeProjectDiagnosticsReady()).toBe(false);
      act(() => useCommandStore.setState({ nativeWorkingRevision: 4 }));
      await act(async () => {});
      await act(async () =>
        finish(reply(4, { projectionRevision: projection + 1, diagnostics: [downstream] })),
      );
      expect(currentNativeValidationStatus()).toBe('superseded');
      expect(nativeProjectDiagnosticsSettled()).toBe(false);
      expect(nativeProjectDiagnosticsReady()).toBe(false);
      expect(result.current.diagnostics.map((entry) => entry.code)).toEqual([nextStage1.code]);
      let done!: () => void;
      act(() => {
        done = beginExplicitNativeValidation();
      });
      expect(result.current.checking).toBe(true);
      act(() => done());
      expect(result.current.checking).toBe(false);
    } finally {
      unmount();
      vi.useRealTimers();
    }
  });

  it('keeps the previous findings visible until the next revision completes', async () => {
    const project = toJsonValue(createAuthoringProject());
    expect(
      useProjectStore.getState().loadProjectDocument({
        document: project,
        savedDocument: project,
        projectPath: '/tmp/diagnostic-flicker',
        projectFilePath: '/tmp/diagnostic-flicker/project.yaml',
        projectSessionId: session,
        scriptSourcePaths: {},
      }),
    ).toBe(true);
    useCommandStore.getState().resetCommandHistory();
    useCommandStore.getState().enableNativeCommandMode(0);

    const previous = {
      code: 'room.description.empty',
      severity: 'warning' as const,
      path: '/rooms/room/data/description',
      category: 'Room validation',
      message: 'Room description is empty.',
    };
    let finishNext!: (reply: { diagnostics: (typeof previous)[] }) => void;
    const validate = vi.fn((_session: string, revision: number) =>
      revision === 0
        ? Promise.resolve({ diagnostics: [previous] })
        : new Promise<{ diagnostics: (typeof previous)[] }>((resolve) => {
            finishNext = resolve;
          }),
    );
    installNativeValidationFixture(validate);
    const { unmount } = renderHook(() => useNativeProjectDiagnostics());
    try {
      await act(async () => {
        await refreshNativeProjectDiagnostics();
      });
      expect(nativeProjectDiagnosticsReady()).toBe(true);
      expect(currentNativeProjectDiagnostics()).toEqual([
        { ...previous, observedAgainst: 'working' },
      ]);

      act(() => useCommandStore.setState({ nativeMutationPending: true }));
      expect(currentNativeProjectDiagnostics()).toEqual([
        { ...previous, observedAgainst: 'working' },
      ]);

      act(() =>
        useCommandStore.setState({ nativeMutationPending: false, nativeWorkingRevision: 1 }),
      );
      await waitFor(() =>
        expect(validate).toHaveBeenCalledWith(
          session,
          1,
          false,
          useProjectStore.getState().projectRevision,
        ),
      );
      expect(nativeProjectDiagnosticsReady()).toBe(false);
      expect(currentNativeProjectDiagnostics()).toEqual([
        { ...previous, observedAgainst: 'working' },
      ]);

      await act(async () => finishNext({ diagnostics: [] }));
      await waitFor(() => expect(nativeProjectDiagnosticsReady()).toBe(true));
      expect(currentNativeProjectDiagnostics()).toEqual([]);
    } finally {
      unmount();
    }
  });
});
