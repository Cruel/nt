import type {
  FocusedDialogueSpeechScrub,
  FocusedSpeechAudition,
} from '../../shared/preview-protocol';
import type {
  FocusedSimulationCommand,
  FocusedSimulationState,
} from '../../shared/focused-preview-contracts';
import {
  type PreviewPlayerHandle,
  type PreviewPlayerOperation,
  type PreviewPlayerResult,
  samePreviewPlayerHandle,
  previewRollbackInspectionSchema,
} from '../../shared/preview-player-protocol';
import { useCallback, useEffect, useMemo, useRef, type RefObject } from 'react';
import {
  PREVIEW_PROTOCOL_VERSION,
  type EditorToPreviewMessage,
  type EnginePreviewSettings,
  type EnginePreviewSession,
  type AuthoredPreviewEnvironment,
  type PreviewDocument,
  type PreviewMode,
  type PreviewShortcutMode,
  type FocusedControllerAction,
  type FocusedAudioAction,
  type FocusedAudioCamera,
  type FocusedControllerInputs,
  type FocusedControllerState,
  type StageViewportEditConfig,
  type StageViewportInspectionConfig,
  type StageViewportInspectionSnapshot,
  type WorldViewportStyle,
  type StageViewportInput,
  type PreviewToEditorMessage,
  type DevtoolsDebugReport,
  type RuntimeFastForwardResult,
  isPreviewToEditorMessage,
  isStageViewportHoverInput,
  validatePreviewHandshake,
} from '../../shared/preview-protocol';
import type { AssetProfilerWirePayload } from '../../shared/asset-profiler-protocol';
import type { PreviewWheelPolicy } from '../../shared/preview-wheel-routing';
import { measureProjectEdit } from '@/commands/project-edit-timings';
import type {
  AppliedPreviewDocumentResult,
  FocusedRecordPreviewDocument,
  StageTransformDelta,
  StageTransientClear,
  StageTransientPatch,
} from '../../shared/focused-preview-contracts';

type EditorCommandWithoutRequest = EditorToPreviewMessage extends infer Message
  ? Message extends EditorToPreviewMessage
    ? Omit<Message, 'version' | 'requestId'>
    : never
  : never;

interface PendingRequest {
  resolve: (value?: unknown) => void;
  reject: (error: Error) => void;
  timeout: number;
  expectedPayload?:
    | 'asset-profiler'
    | 'debug-report'
    | 'focused-document'
    | 'stage-viewport-inspection';
  hasRetiredOverlayIds?: boolean;
  player?:
    | { kind: 'handle'; leaseId: string; transportGeneration: number }
    | { kind: 'operation'; handle: PreviewPlayerHandle; operation: PreviewPlayerOperation['type'] };
  payload?:
    | AssetProfilerWirePayload
    | DevtoolsDebugReport
    | AppliedPreviewDocumentResult
    | StageViewportInspectionSnapshot;
}

const FOCUSED_PREVIEW_COMMAND_TIMEOUT_MS = 30_000;

export class PreviewCommandError extends Error {
  readonly code?: string;

  constructor(message: string, code?: string) {
    super(message);
    this.name = 'PreviewCommandError';
    this.code = code;
  }
}

function isRecord(value: unknown): value is Record<string, unknown> {
  return typeof value === 'object' && value !== null && !Array.isArray(value);
}

interface PreviewTransportOptions {
  iframeRef: RefObject<HTMLIFrameElement | null>;
  session: EnginePreviewSession | null;
  onReady: () => void;
  onMessage: (message: PreviewToEditorMessage) => void | boolean;
  onError: (message: string) => void;
  timeoutMs?: number;
  measureProjectViewport?: boolean;
}

export function usePreviewTransport({
  iframeRef,
  session,
  onReady,
  onMessage,
  onError,
  timeoutMs = 5000,
  measureProjectViewport = true,
}: PreviewTransportOptions) {
  const portRef = useRef<MessagePort | null>(null);
  const pendingRef = useRef(new Map<string, PendingRequest>());
  const playerTransportGeneration = useRef<number | null>(null);
  const playerLeaseId = useRef<string | null>(null);
  const cancelPlayerRequests = useCallback(() => {
    for (const [id, pending] of pendingRef.current) {
      if (!pending.player) continue;
      window.clearTimeout(pending.timeout);
      pendingRef.current.delete(id);
      pending.reject(
        new PreviewCommandError(
          'Preview player request was superseded by a runtime replacement.',
          'preview.runtime.stale_handle',
        ),
      );
    }
  }, []);
  const simulationState = useRef<FocusedSimulationState | null>(null);
  const simulationListeners = useRef(new Set<(state: FocusedSimulationState | null) => void>());
  const subscribeFocusedSimulation = useCallback(
    (listener: (state: FocusedSimulationState | null) => void) => {
      simulationListeners.current.add(listener);
      listener(simulationState.current);
      return () => {
        simulationListeners.current.delete(listener);
      };
    },
    [],
  );
  const controllerState = useRef<FocusedControllerState | null>(null);
  const controllerListeners = useRef(new Set<(state: FocusedControllerState | null) => void>());
  const subscribeFocusedControllerState = useCallback(
    (listener: (state: FocusedControllerState | null) => void) => {
      controllerListeners.current.add(listener);
      listener(controllerState.current);
      return () => {
        controllerListeners.current.delete(listener);
      };
    },
    [],
  );
  const stageConfigRef = useRef<StageViewportEditConfig | null>(null);
  type CameraPreviewPlacement =
    import('../../shared/camera-preview-preferences').CameraPreviewPlacement;
  const cameraPreferenceListeners = useRef(new Set<(prefs: CameraPreviewPlacement) => void>());
  const subscribeStageCameraPreviewPreferences = useCallback(
    (listener: (prefs: CameraPreviewPlacement) => void) => {
      cameraPreferenceListeners.current.add(listener);
      return () => {
        cameraPreferenceListeners.current.delete(listener);
      };
    },
    [],
  );
  const inspectionListeners = useRef(
    new Set<(snapshot: StageViewportInspectionSnapshot) => void>(),
  );
  const subscribeStageViewportInspection = useCallback(
    (listener: (snapshot: StageViewportInspectionSnapshot) => void) => {
      inspectionListeners.current.add(listener);
      return () => {
        inspectionListeners.current.delete(listener);
      };
    },
    [],
  );
  const admittedStageConfig = useRef<{
    sequence: number;
    configuration: StageViewportEditConfig | null;
  }>({
    sequence: 0,
    configuration: null,
  });
  const stageConfigListeners = useRef(new Set<() => void>());
  const stageConfigSequence = useRef(0);
  const stageConfigPending = useRef(false);
  const publishStageConfiguration = useCallback((configuration: StageViewportEditConfig | null) => {
    stageConfigRef.current = configuration;
    for (const listener of stageConfigListeners.current) listener();
  }, []);
  const stageInputConfiguration = useCallback(() => stageConfigRef.current, []);
  const subscribeStageInputConfiguration = useCallback((listener: () => void) => {
    stageConfigListeners.current.add(listener);
    return () => {
      stageConfigListeners.current.delete(listener);
    };
  }, []);
  const sendStageInput = useCallback((input: StageViewportInput) => {
    if (input.kind === 'hover' && (stageConfigPending.current || !isStageViewportHoverInput(input)))
      return;
    const configuration = stageConfigRef.current;
    if (
      configuration?.configurationId !== input.configurationId ||
      configuration.routeId !== input.routeId
    )
      return;
    portRef.current?.postMessage({
      version: PREVIEW_PROTOCOL_VERSION,
      type: 'stage-viewport-input',
      ...input,
    });
  }, []);
  const onReadyRef = useRef(onReady);
  const onMessageRef = useRef(onMessage);
  const onErrorRef = useRef(onError);
  onReadyRef.current = onReady;
  onMessageRef.current = onMessage;
  onErrorRef.current = onError;

  const cleanupPort = useCallback(() => {
    playerTransportGeneration.current = null;
    playerLeaseId.current = null;
    simulationState.current = null;
    for (const listener of simulationListeners.current) listener(null);
    controllerState.current = null;
    for (const listener of controllerListeners.current) listener(null);
    stageConfigSequence.current++;
    admittedStageConfig.current = { sequence: stageConfigSequence.current, configuration: null };
    stageConfigPending.current = false;
    publishStageConfiguration(null);
    for (const pending of pendingRef.current.values()) {
      window.clearTimeout(pending.timeout);
      pending.reject(new Error('Preview disconnected before command completed.'));
    }
    pendingRef.current.clear();
    portRef.current?.close();
    portRef.current = null;
  }, [publishStageConfiguration]);

  useEffect(() => cleanupPort, [cleanupPort]);

  useEffect(() => {
    if (!session) return;
    const timer = window.setTimeout(() => {
      onErrorRef.current('Engine preview handshake timed out.');
    }, timeoutMs);

    const handleMessage = (event: MessageEvent) => {
      if (!validatePreviewHandshake(event, iframeRef.current?.contentWindow ?? null, session)) {
        return;
      }
      window.clearTimeout(timer);
      cleanupPort();
      const channel = new MessageChannel();
      portRef.current = channel.port1;
      const leaseId = crypto.randomUUID();
      playerLeaseId.current = leaseId;
      channel.port1.onmessage = (portEvent) => {
        if (portRef.current !== channel.port1) return;
        const message = portEvent.data;
        if (
          isRecord(message) &&
          message.type === 'devtools-debug-report' &&
          typeof message.requestId === 'string' &&
          !isPreviewToEditorMessage(message)
        ) {
          const pending = pendingRef.current.get(message.requestId);
          if (pending?.expectedPayload === 'debug-report') {
            window.clearTimeout(pending.timeout);
            pendingRef.current.delete(message.requestId);
            pending.reject(
              new PreviewCommandError(
                'Preview sent an invalid debug report.',
                'devtools.invalid-debug-report',
              ),
            );
            return;
          }
          onErrorRef.current('Preview sent an invalid debug report.');
          return;
        }
        if (
          isRecord(message) &&
          message.type === 'runtime-asset-profiler' &&
          typeof message.requestId === 'string' &&
          !isPreviewToEditorMessage(message)
        ) {
          const pending = pendingRef.current.get(message.requestId);
          if (pending?.expectedPayload === 'asset-profiler') {
            window.clearTimeout(pending.timeout);
            pendingRef.current.delete(message.requestId);
            pending.reject(
              new PreviewCommandError(
                'Preview sent an invalid asset profiler payload.',
                'asset-profiler.invalid-payload',
              ),
            );
            return;
          }
          onErrorRef.current('Preview sent an invalid asset profiler payload.');
          return;
        }
        if (!isPreviewToEditorMessage(message)) {
          if (isRecord(message) && typeof message.requestId === 'string') {
            const pending = pendingRef.current.get(message.requestId);
            if (pending?.player) {
              window.clearTimeout(pending.timeout);
              pendingRef.current.delete(message.requestId);
              pending.reject(
                new PreviewCommandError(
                  'Preview sent an invalid player result.',
                  'preview.player.invalid-result',
                ),
              );
              return;
            }
          }
          onErrorRef.current('Preview sent an unsupported protocol message.');
          return;
        }
        if (message.type === 'stage-viewport-inspection') {
          const pending = pendingRef.current.get(message.requestId);
          if (pending?.expectedPayload === 'stage-viewport-inspection' && !pending.payload)
            pending.payload = message.snapshot;
          for (const listener of inspectionListeners.current) listener(message.snapshot);
          return;
        }
        if (message.type === 'stage-camera-preview-preferences') {
          const config = stageConfigRef.current;
          if (
            message.configurationId === config?.configurationId &&
            message.routeId === config.routeId
          )
            for (const listener of cameraPreferenceListeners.current) listener(message.preferences);
          return;
        }
        if (message.type === 'runtime-asset-profiler') {
          const pending = pendingRef.current.get(message.requestId);
          if (!pending || pending.expectedPayload !== 'asset-profiler' || pending.payload) {
            onErrorRef.current('Preview sent an unmatched asset profiler payload.');
            if (pending?.expectedPayload === 'asset-profiler') {
              window.clearTimeout(pending.timeout);
              pendingRef.current.delete(message.requestId);
              pending.reject(
                new PreviewCommandError(
                  'Preview sent more than one asset profiler payload for a request.',
                  'asset-profiler.duplicate-payload',
                ),
              );
            }
          } else {
            pending.payload = message.payload;
          }
        }
        if (message.type === 'devtools-debug-report') {
          const pending = pendingRef.current.get(message.requestId);
          if (!pending || pending.expectedPayload !== 'debug-report' || pending.payload) {
            onErrorRef.current('Preview sent an unmatched debug report.');
            if (pending?.expectedPayload === 'debug-report') {
              window.clearTimeout(pending.timeout);
              pendingRef.current.delete(message.requestId);
              pending.reject(
                new PreviewCommandError(
                  'Preview sent more than one debug report for a request.',
                  'devtools.duplicate-debug-report',
                ),
              );
            }
          } else {
            pending.payload = message.report;
          }
        }
        if (message.type === 'focused-document-applied') {
          const pending = pendingRef.current.get(message.requestId);
          if (!pending || pending.expectedPayload !== 'focused-document' || pending.payload) {
            onErrorRef.current('Preview sent an unmatched focused-document result.');
            if (pending?.expectedPayload === 'focused-document') {
              window.clearTimeout(pending.timeout);
              pendingRef.current.delete(message.requestId);
              pending.reject(
                new PreviewCommandError(
                  'Preview sent more than one focused-document result for a request.',
                  'focused-preview.duplicate-result',
                ),
              );
            }
          } else {
            pending.payload = { ...message.result, sampleGeneration: message.applySequence };
            const admitted = admittedStageConfig.current;
            const configuration = admitted.configuration;
            if (
              configuration &&
              message.result.disposition !== 'superseded' &&
              message.result.kind === (configuration.ownerKind ?? 'stage-preview') &&
              configuration.projectInstanceId === message.result.projectInstanceId &&
              configuration.recordId === message.result.recordId
            ) {
              // Room mount authority is re-admitted from the new native proof.
              const next =
                configuration.ownerKind === 'room-preview'
                  ? null
                  : { ...configuration, revision: message.result.revision };
              admittedStageConfig.current = { ...admitted, configuration: next };
              if (
                stageConfigRef.current?.configurationId === configuration.configurationId &&
                stageConfigRef.current.routeId === configuration.routeId
              )
                publishStageConfiguration(next);
            }
          }
        }
        if (
          message.type === 'preview-player-handle-result' ||
          message.type === 'preview-player-result'
        ) {
          const pending = pendingRef.current.get(message.requestId);
          if (!pending?.player) return;
          window.clearTimeout(pending.timeout);
          pendingRef.current.delete(message.requestId);
          const rejectStale = () =>
            pending.reject(
              new PreviewCommandError(
                'Preview player response belongs to a replaced generation.',
                'preview.runtime.stale_handle',
              ),
            );
          if (message.type === 'preview-player-handle-result') {
            if (
              pending.player.kind !== 'handle' ||
              message.handle.leaseId !== pending.player.leaseId ||
              message.handle.leaseId !== playerLeaseId.current ||
              message.handle.transportGeneration !== pending.player.transportGeneration ||
              message.handle.transportGeneration !== playerTransportGeneration.current
            ) {
              rejectStale();
              return;
            }
            pending.resolve(message.handle);
            return;
          }
          if (
            pending.player.kind !== 'operation' ||
            !samePreviewPlayerHandle(pending.player.handle, message.requestHandle) ||
            message.requestHandle.leaseId !== playerLeaseId.current ||
            message.requestHandle.transportGeneration !== playerTransportGeneration.current
          ) {
            rejectStale();
            return;
          }
          const response = message.response;
          if (!response.ok) {
            pending.reject(
              new PreviewCommandError(
                response.diagnostics[0]?.message ?? 'Preview player operation failed.',
                response.diagnostics[0]?.code,
              ),
            );
            return;
          }
          const handle = {
            leaseId: message.requestHandle.leaseId,
            transportGeneration: message.requestHandle.transportGeneration,
            sessionGeneration: response.sessionGeneration,
            backendGeneration: response.backendGeneration,
          };
          const reset = pending.player.operation === 'preview.profile.reset';
          if (
            reset
              ? handle.sessionGeneration <= message.requestHandle.sessionGeneration ||
                handle.backendGeneration <= message.requestHandle.backendGeneration
              : !samePreviewPlayerHandle(handle, message.requestHandle)
          ) {
            rejectStale();
            return;
          }
          const needsRollback =
            pending.player.operation === 'preview.rollback.inspect' ||
            pending.player.operation === 'preview.rollback.setEnabled';
          const rollback = previewRollbackInspectionSchema.safeParse(response.result);
          if (needsRollback !== rollback.success) {
            pending.reject(
              new PreviewCommandError(
                'Preview player operation returned the wrong result type.',
                'preview.player.invalid-result',
              ),
            );
            return;
          }
          pending.resolve({
            handle,
            ...(rollback.success ? { rollback: rollback.data } : {}),
          } satisfies PreviewPlayerResult);
          return;
        }
        if (message.type === 'command-result' || message.type === 'runtime-fast-forward-result') {
          const pending = pendingRef.current.get(message.requestId);
          if (pending) {
            window.clearTimeout(pending.timeout);
            pendingRef.current.delete(message.requestId);
            if (message.type === 'runtime-fast-forward-result') {
              if (pending.player)
                pending.reject(
                  new PreviewCommandError(
                    'Preview sent an unrelated result.',
                    'preview.player.invalid-result',
                  ),
                );
              else pending.resolve(message.result);
            } else if (message.ok) {
              if (pending.player) {
                pending.reject(
                  new PreviewCommandError(
                    'Preview acknowledged a player request without a typed result.',
                    'preview.player.missing-result',
                  ),
                );
              } else if (pending.expectedPayload && !pending.payload) {
                pending.reject(
                  new PreviewCommandError(
                    pending.expectedPayload === 'asset-profiler'
                      ? 'Preview acknowledged an asset profiler request without a payload.'
                      : pending.expectedPayload === 'debug-report'
                        ? 'Preview acknowledged a debug-report request without a payload.'
                        : 'Preview acknowledged a focused-document request without a result.',
                    pending.expectedPayload === 'asset-profiler'
                      ? 'asset-profiler.missing-payload'
                      : pending.expectedPayload === 'debug-report'
                        ? 'devtools.missing-debug-report'
                        : 'focused-preview.missing-result',
                  ),
                );
              } else {
                pending.resolve(pending.payload);
              }
            } else {
              pending.reject(
                new PreviewCommandError(
                  message.error ?? 'Preview command failed.',
                  message.errorCode,
                ),
              );
            }
          }
        }
        if (message.type === 'ready') {
          if (playerTransportGeneration.current !== message.transportGeneration)
            cancelPlayerRequests();
          playerTransportGeneration.current = message.transportGeneration;
          onReadyRef.current();
        }
        if (message.type === 'focused-simulation-state') {
          simulationState.current = message.state;
          for (const listener of simulationListeners.current) listener(message.state);
        }
        if (message.type === 'focused-controller-state') {
          controllerState.current = message;
          for (const listener of controllerListeners.current) listener(message);
        }
        onMessageRef.current(message);
      };
      channel.port1.start();
      iframeRef.current?.contentWindow?.postMessage(
        {
          type: 'noveltea-preview-connect',
          version: PREVIEW_PROTOCOL_VERSION,
          sessionToken: session.sessionToken,
          previewPlayerLeaseId: leaseId,
        },
        session.origin,
        [channel.port2],
      );
    };

    window.addEventListener('message', handleMessage);
    return () => {
      window.clearTimeout(timer);
      window.removeEventListener('message', handleMessage);
      cleanupPort();
    };
  }, [cleanupPort, iframeRef, session, timeoutMs, publishStageConfiguration, cancelPlayerRequests]);

  const send = useCallback(
    <TResult = void>(
      message: EditorCommandWithoutRequest,
      options?: {
        expectedPayload?: PendingRequest['expectedPayload'];
        timeoutMs?: number;
        disconnectedMessage?: string;
      },
    ) => {
      const port = portRef.current;
      if (!port) {
        return Promise.reject(
          new Error(
            options?.disconnectedMessage ??
              `Engine preview is not connected; cannot send '${message.type}'.`,
          ),
        );
      }
      if (
        message.type === 'runtime-load-compiled-project' ||
        message.type === 'runtime-reset' ||
        message.type === 'runtime-start' ||
        message.type === 'runtime-stop' ||
        (message.type === 'preview-player-request' &&
          message.operation.type === 'preview.profile.reset')
      )
        cancelPlayerRequests();
      const requestId = crypto.randomUUID();
      const payload = {
        ...message,
        version: PREVIEW_PROTOCOL_VERSION,
        requestId,
      } as EditorToPreviewMessage;
      return new Promise<TResult>((resolve, reject) => {
        const commandTimeoutMs = options?.timeoutMs ?? timeoutMs;
        const timeout = window.setTimeout(() => {
          pendingRef.current.delete(requestId);
          reject(new Error(`Preview command timed out: ${payload.type}`));
        }, commandTimeoutMs);
        pendingRef.current.set(requestId, {
          resolve: resolve as (value?: unknown) => void,
          reject,
          timeout,
          expectedPayload: options?.expectedPayload,
          player:
            payload.type === 'preview-player-handle'
              ? {
                  kind: 'handle',
                  leaseId: payload.leaseId,
                  transportGeneration: payload.transportGeneration,
                }
              : payload.type === 'preview-player-request'
                ? { kind: 'operation', handle: payload.handle, operation: payload.operation.type }
                : undefined,
          hasRetiredOverlayIds:
            payload.type === 'apply-focused-editor-document' &&
            Boolean(payload.retiredOverlayIds?.length),
        });
        port.postMessage(payload);
      });
    },
    [timeoutMs, cancelPlayerRequests],
  );

  return useMemo(
    () => ({
      cleanupPort,
      stageInputConfiguration,
      subscribeStageInputConfiguration,
      subscribeFocusedControllerState,
      subscribeFocusedSimulation,
      controlFocusedSimulation: (generation: number, command: FocusedSimulationCommand) =>
        send({ type: 'control-focused-simulation', generation, ...command }),
      isFocusedControllerActive: (generation: number) =>
        controllerState.current?.generation === generation &&
        controllerState.current.mode !== 'neutral',
      sendStageInput,
      reset: () => send({ type: 'runtime-reset' }),
      runtimeReset: () => send({ type: 'runtime-reset' }),
      requestPreviewPlayerHandle: () => {
        const generation = playerTransportGeneration.current;
        const leaseId = playerLeaseId.current;
        return generation === null || leaseId === null
          ? Promise.reject(new PreviewCommandError('Preview transport is not ready.'))
          : send<PreviewPlayerHandle>({
              type: 'preview-player-handle',
              leaseId,
              transportGeneration: generation,
            });
      },
      requestPreviewPlayer: (handle: PreviewPlayerHandle, operation: PreviewPlayerOperation) =>
        handle.transportGeneration !== playerTransportGeneration.current ||
        handle.leaseId !== playerLeaseId.current
          ? Promise.reject(
              new PreviewCommandError(
                'Preview transport generation has been replaced.',
                'preview.runtime.stale_handle',
              ),
            )
          : send<PreviewPlayerResult>({ type: 'preview-player-request', handle, operation }),
      loadCompiledProject: (artifactHandle: string) =>
        send(
          {
            type: 'runtime-load-compiled-project',
            artifactHandle,
          },
          {
            disconnectedMessage:
              'Engine preview is not connected while loading the prepared runtime project.',
          },
        ),
      installPreparedVideo: (
        videoHandle: string,
        sessionGeneration: string,
        waitGeneration: string,
      ) =>
        send(
          {
            type: 'runtime-install-prepared-video',
            videoHandle,
            sessionGeneration,
            waitGeneration,
          },
          {
            disconnectedMessage:
              'Engine preview is not connected while installing a prepared video.',
          },
        ),
      installPlaceholderVideo: (
        placeholderVideo: import('../../shared/preview-protocol').PlaceholderVideoTiming,
        sessionGeneration: string,
        waitGeneration: string,
      ) =>
        send(
          {
            type: 'runtime-install-placeholder-video',
            placeholderVideo,
            sessionGeneration,
            waitGeneration,
          },
          {
            disconnectedMessage:
              'Engine preview is not connected while installing a placeholder video.',
          },
        ),
      startRuntime: () => send({ type: 'runtime-start' }),
      stopRuntime: () => send({ type: 'runtime-stop' }),
      stepRuntime: (deltaSeconds?: number) =>
        send(
          deltaSeconds === undefined
            ? { type: 'runtime-step' }
            : { type: 'runtime-step', deltaSeconds },
        ),
      continueRuntime: () => send({ type: 'runtime-continue' }),
      fastForwardRuntimeToInput: () =>
        send<RuntimeFastForwardResult>({ type: 'runtime-fast-forward-to-input' }),
      selectDialogueChoice: (edgeId: string) => send({ type: 'runtime-dialogue-choice', edgeId }),
      selectSceneChoice: (optionId: string) => send({ type: 'runtime-scene-choice', optionId }),
      navigateRuntime: (exitId: string) => send({ type: 'runtime-navigate', exitId }),
      selectRuntimeSubjects: (
        subjects: import('../../shared/preview-protocol').PreviewInteractionSubject[],
      ) => send({ type: 'runtime-select-subjects', subjects }),
      primaryActivateRuntimeSubject: (
        subject: import('../../shared/preview-protocol').PreviewInteractionSubject,
      ) => send({ type: 'runtime-primary-activate', subject }),
      openRuntimeVerbMenu: (
        subject: import('../../shared/preview-protocol').PreviewInteractionSubject,
      ) => send({ type: 'runtime-open-verb-menu', subject }),
      clearRuntimeSubjectSelection: () => send({ type: 'runtime-clear-subject-selection' }),
      runRuntimeInteraction: (
        verbId: string,
        bindings: Array<{
          slotId: string;
          subject: import('../../shared/preview-protocol').PreviewInteractionSubject;
        }>,
      ) => send({ type: 'runtime-run-interaction', verbId, bindings }),
      requestRuntimeDebugSnapshot: () => send({ type: 'runtime-request-debug-snapshot' }),
      requestDevtoolsSnapshot: () => send({ type: 'devtools-request-snapshot' }),
      requestDevtoolsDebugReport: () =>
        send<DevtoolsDebugReport>(
          { type: 'devtools-request-debug-report' },
          { expectedPayload: 'debug-report' },
        ),
      clearDevtoolsConsole: () => send({ type: 'devtools-clear-console' }),
      clearDevtoolsTrace: () => send({ type: 'devtools-clear-trace' }),
      setRmlUiDebugger: (visible: boolean, context: string) =>
        send({ type: 'devtools-set-rmlui-debugger', visible, context }),
      requestAssetProfiler: (cursor?: { sessionId: bigint; afterSequence: bigint }) =>
        send<AssetProfilerWirePayload>(
          cursor
            ? {
                type: 'runtime-request-asset-profiler',
                mode: 'delta',
                sessionId: cursor.sessionId.toString(),
                afterSequence: cursor.afterSequence.toString(),
              }
            : { type: 'runtime-request-asset-profiler', mode: 'full' },
          { expectedPayload: 'asset-profiler' },
        ),
      setRuntimeVariable: (variableId: string, value: unknown) =>
        send({ type: 'runtime-set-variable', variableId, value }),
      resetRuntimeVariable: (variableId: string) =>
        send({ type: 'runtime-reset-variable', variableId }),
      giveRuntimeObject: (objectId: string) => send({ type: 'runtime-give-object', objectId }),
      removeRuntimeInventoryObject: (objectId: string) =>
        send({ type: 'runtime-remove-inventory-object', objectId }),
      teleportRuntimeRoom: (roomId: string) => send({ type: 'runtime-teleport-room', roomId }),
      createRuntimeInstance: (
        instanceKind: 'room' | 'character' | 'interactable',
        sourceKind: 'definition' | 'archetype' | 'compiled' | 'effective',
        sourceId: string,
      ) => send({ type: 'runtime-create-instance', instanceKind, sourceKind, sourceId }),
      replaceRuntimeInstanceConfiguration: (
        instanceKind: 'room' | 'character' | 'interactable',
        instanceId: string,
        sourceKind: 'archetype' | 'compiled' | 'effective',
        sourceId: string,
      ) =>
        send({
          type: 'runtime-replace-instance-configuration',
          instanceKind,
          instanceId,
          sourceKind,
          sourceId,
        }),
      clearRuntimeInstanceConfiguration: (
        instanceKind: 'room' | 'character' | 'interactable',
        instanceId: string,
      ) => send({ type: 'runtime-clear-instance-configuration', instanceKind, instanceId }),
      destroyRuntimeInstance: (
        instanceKind: 'room' | 'character' | 'interactable',
        instanceId: string,
      ) => send({ type: 'runtime-destroy-instance', instanceKind, instanceId }),
      retargetRuntimeRoomExit: (roomId: string, exitId: string, targetRoomId: string) =>
        send({ type: 'runtime-retarget-room-exit', roomId, exitId, targetRoomId }),
      play: () => send({ type: 'play' }),
      stop: () => send({ type: 'stop' }),
      loadPreviewDocument: (document: PreviewDocument, environment?: AuthoredPreviewEnvironment) =>
        environment === undefined
          ? send({ type: 'load-preview-document', document })
          : send({ type: 'load-preview-document', document, environment }),
      updatePreviewDocument: (
        document: PreviewDocument,
        environment?: AuthoredPreviewEnvironment,
      ) =>
        environment === undefined
          ? send({ type: 'update-preview-document', document })
          : send({ type: 'update-preview-document', document, environment }),
      applyFocusedEditorDocument: (
        document: FocusedRecordPreviewDocument,
        applySequence: number,
        retiredOverlayIds?: string[],
      ) =>
        send<AppliedPreviewDocumentResult>(
          {
            type: 'apply-focused-editor-document',
            document,
            applySequence,
            ...(retiredOverlayIds?.length ? { retiredOverlayIds } : {}),
          },
          {
            expectedPayload: 'focused-document',
            timeoutMs: FOCUSED_PREVIEW_COMMAND_TIMEOUT_MS,
          },
        ),
      setPreviewMode: (mode: PreviewMode) => send({ type: 'set-preview-mode', mode }),
      setFocusedAudioAudition: (
        generation: number,
        action: FocusedAudioAction,
        camera: FocusedAudioCamera,
        nodePath?: string[],
      ) =>
        send({
          type: 'set-focused-audio-audition',
          generation,
          action,
          camera,
          ...(nodePath ? { nodePath } : {}),
        }),
      setFocusedControllerMode: (
        generation: number,
        requestSeq: number,
        action: FocusedControllerAction,
        inputs?: FocusedControllerInputs,
      ) =>
        send({
          type: 'set-focused-controller-mode',
          generation,
          requestSeq,
          action,
          ...(inputs === undefined ? {} : { inputs }),
        }),
      setFocusedLayoutFeedImage: (
        port: string,
        image: { width: number; height: number; rgbaBase64: string } | null,
      ) =>
        send({
          type: 'set-focused-layout-feed-image',
          port,
          image,
        }),
      clearFocusedLayoutFeedImages: () =>
        send({
          type: 'clear-focused-layout-feed-images',
        }),
      setFocusedPreviewSampleTime: (
        generation: number,
        requestSeq: number,
        sampleTimeMs: number | null,
        textPlaybackAction?: 'sample' | 'advance' | 'click' | 'replay',
        videoTargetNodePath?: string[],
        revealMode?: 'ordinary' | 'instant' | 'click-ahead',
        speechAudition?: FocusedSpeechAudition,
        dialogueSpeechScrub?: FocusedDialogueSpeechScrub,
      ) =>
        send({
          type: 'set-focused-preview-sample-time',
          generation,
          requestSeq,
          sampleTimeMs,
          ...(textPlaybackAction ? { textPlaybackAction } : {}),
          ...(revealMode ? { revealMode } : {}),
          ...(speechAudition ? { speechAudition } : {}),
          ...(dialogueSpeechScrub ? { dialogueSpeechScrub } : {}),
          ...(videoTargetNodePath && videoTargetNodePath.length > 0 ? { videoTargetNodePath } : {}),
        }),
      applyStageTransformDelta: (delta: StageTransformDelta, applySequence: number) =>
        send<AppliedPreviewDocumentResult>(
          { type: 'apply-stage-transform-delta', delta, applySequence },
          {
            expectedPayload: 'focused-document',
            timeoutMs: FOCUSED_PREVIEW_COMMAND_TIMEOUT_MS,
          },
        ),
      applyStageTransientPatch: (patch: StageTransientPatch) =>
        send({ type: 'apply-stage-transient-patch', patch }),
      clearStageTransientPatch: (clear: StageTransientClear) =>
        send({ type: 'clear-stage-transient-patch', clear }),
      markStageTransientCommitted: (clear: StageTransientClear) =>
        send({ type: 'mark-stage-transient-committed', clear }),
      setStageViewportEdit: async (configuration: StageViewportEditConfig | null) => {
        const sequence = ++stageConfigSequence.current;
        const port = portRef.current;
        stageConfigPending.current = true;
        // Keep the old surface until the replacement is acknowledged, but
        // revoke input immediately when leaving Edit.
        if (!configuration) {
          publishStageConfiguration(null);
        } else if (stageConfigRef.current) {
          const old = stageConfigRef.current;
          // Invalidate hover immediately, without interrupting a same-owner
          // gesture while its replacement configuration is in flight.
          publishStageConfiguration(
            old.routeId === configuration.routeId &&
              old.configurationId === configuration.configurationId &&
              old.projectInstanceId === configuration.projectInstanceId &&
              old.recordId === configuration.recordId
              ? { ...old }
              : null,
          );
        }
        const next = configuration ? { ...configuration, hostInput: true } : null;
        const startedAt = performance.now();
        try {
          await send({ type: 'set-stage-viewport-edit', configuration: next });
          if (next && measureProjectViewport)
            measureProjectEdit('stage-edit-configure', startedAt, {
              path: `/stages/${next.recordId}`,
              sequence,
            });
        } catch (error) {
          if (sequence === stageConfigSequence.current) {
            stageConfigPending.current = false;
            // An earlier request may have succeeded while this one was pending.
            // Recover the last acknowledged configuration, not the optimistic
            // request or the surface snapshot kept during configuration.
            const admitted = admittedStageConfig.current.configuration;
            publishStageConfiguration(
              configuration &&
                admitted &&
                admitted.configurationId === configuration.configurationId &&
                admitted.routeId === configuration.routeId &&
                admitted.projectInstanceId === configuration.projectInstanceId &&
                admitted.recordId === configuration.recordId
                ? { ...admitted }
                : null,
            );
          }
          throw error;
        }
        if (port && portRef.current === port && sequence > admittedStageConfig.current.sequence)
          admittedStageConfig.current = { sequence, configuration: next };
        if (sequence === stageConfigSequence.current) {
          stageConfigPending.current = false;
          publishStageConfiguration(next);
        }
      },
      subscribeStageCameraPreviewPreferences,
      subscribeStageViewportInspection,
      setStageViewportInspection: (
        inspection: StageViewportInspectionConfig | null,
      ): Promise<StageViewportInspectionSnapshot | null> =>
        inspection === null
          ? send({ type: 'set-stage-viewport-inspection', inspection: null }).then(() => null)
          : (send(
              { type: 'set-stage-viewport-inspection', inspection },
              { expectedPayload: 'stage-viewport-inspection' },
            ) as Promise<StageViewportInspectionSnapshot>),
      setStageCameraPreview: (preferences: CameraPreviewPlacement | null) =>
        send({ type: 'set-stage-camera-preview', preferences }),
      resetStageWorkspaceCamera: () => send({ type: 'reset-stage-workspace-camera' }),
      setStageViewportStyle: (
        style: WorldViewportStyle,
        showHitRegions = false,
        fadeHitRegions = false,
        canvasStyle?: WorldViewportStyle,
      ) =>
        send({
          type: 'set-stage-viewport-style',
          style,
          ...(canvasStyle ? { canvasStyle } : {}),
          showHitRegions,
          ...(fadeHitRegions ? { fadeHitRegions } : {}),
        }),
      finishStageViewportDrag: (configurationId: string, dragId: string) =>
        send({ type: 'finish-stage-viewport-drag', configurationId, dragId }),
      clearStageViewportOverlays: (configurationId: string) =>
        send({ type: 'clear-stage-viewport-overlays', configurationId }),
      setEngineSettings: (settings: EnginePreviewSettings) =>
        send({ type: 'set-engine-settings', settings }),
      setPreviewActivity: (active: boolean, visible?: boolean) =>
        visible === undefined
          ? send({ type: 'set-preview-activity', active })
          : send({ type: 'set-preview-activity', active, visible }),
      setPreviewWheelRouting: (policy: PreviewWheelPolicy, routeId: string) =>
        send({ type: 'set-preview-wheel-routing', policy, routeId }),
      setPreviewShortcutMode: (mode: PreviewShortcutMode) =>
        send({ type: 'set-preview-shortcut-mode', mode }),
      requestPreviewState: () => send({ type: 'request-preview-state' }),
      requestPreviewSnapshot: (snapshotId: string) =>
        send({ type: 'request-preview-snapshot', snapshotId }),
    }),
    [
      cleanupPort,
      send,
      publishStageConfiguration,
      stageInputConfiguration,
      subscribeStageInputConfiguration,
      subscribeFocusedControllerState,
      subscribeFocusedSimulation,
      sendStageInput,
      subscribeStageCameraPreviewPreferences,
      subscribeStageViewportInspection,
      measureProjectViewport,
    ],
  );
}
