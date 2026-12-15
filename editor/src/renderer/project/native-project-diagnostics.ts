import { useEffect, useMemo, useSyncExternalStore } from 'react';
import type {
  NativeProjectValidationResponse,
  NativeValidationStatus,
  ToolDiagnostic,
} from '../../shared/editor-tooling';
import type { FlowPredictionToolingProjection } from '../../shared/flow-prediction-tooling';
import { jsonValuesEqual } from './json-value';
import { mergeEditorValidationDiagnostics } from '../diagnostics/validation-diagnostic-merge';
import { useCommandStore } from '../commands/command-store';
import { useProjectStore } from './project-store';

function identity() {
  const project = useProjectStore.getState();
  const commands = useCommandStore.getState();
  if (
    !project.nativeSession ||
    !project.projectSessionId ||
    !project.projectInstanceId ||
    commands.nativeProjectSessionId !== project.projectSessionId ||
    commands.nativeWorkingRevision === null ||
    commands.nativeProjectionRevision !== project.projectRevision ||
    commands.nativeMutationPending ||
    commands.nativeMutationFailure
  )
    return null;
  return {
    session: project.projectSessionId,
    instance: project.projectInstanceId,
    revision: commands.nativeWorkingRevision,
    projection: project.projectRevision,
  };
}

// Unavailable admission is still scoped to a particular open Project and
// renderer generation; a null acknowledged identity is not a global identity.
function validationKey(current = identity()): string {
  if (current) return JSON.stringify(current);
  const project = useProjectStore.getState();
  const commands = useCommandStore.getState();
  return JSON.stringify({
    unavailable: true,
    instance: project.projectInstanceId,
    session: project.projectSessionId,
    projection: project.projectRevision,
    commandSession: commands.nativeProjectSessionId,
    revision: commands.nativeWorkingRevision,
    commandProjection: commands.nativeProjectionRevision,
    mutationPending: commands.nativeMutationPending,
    mutationFailure: commands.nativeMutationFailure,
  });
}

const EMPTY_DIAGNOSTICS: ToolDiagnostic[] = [];
let requested = '';
let diagnostics: ToolDiagnostic[] = [];
let visibleInstance: string | null = null;
let retainedComplete: { id: string; instance: string; diagnostics: ToolDiagnostic[] } | null = null;
let validationStatus: NativeValidationStatus = 'superseded';
let stage1: ToolDiagnostic[] = [];
let downstream: ToolDiagnostic[] = [];
let checking = false;
const explicitChecks = new Map<symbol, string | null>();
let checkingTimer: ReturnType<typeof setTimeout> | undefined;
let generation = 0;
let version = 0;
let pending: Promise<NativeValidationStatus> | null = null;
let predictionConsumers = 0;
let predictionKey = '';
let prediction: FlowPredictionToolingProjection | null = null;
const listeners = new Set<() => void>();
function notify() {
  version++;
  for (const listener of listeners) listener();
}

export function currentNativeProjectDiagnostics(): ToolDiagnostic[] {
  const project = useProjectStore.getState();
  const commands = useCommandStore.getState();
  // A pending revision keeps the last completed findings. A fatal mutation
  // instead shows its own diagnostic once refresh has observed the failure.
  if (!project.projectInstanceId || project.projectInstanceId !== visibleInstance)
    return EMPTY_DIAGNOSTICS;
  if (commands.nativeMutationFailure && requested !== validationKey(null)) return EMPTY_DIAGNOSTICS;
  return diagnostics;
}

export function nativeProjectDiagnosticsReady(): boolean {
  return currentNativeValidationStatus() === 'complete';
}

export function currentNativeValidationStatus(): NativeValidationStatus {
  const current = identity();
  if (requested !== validationKey(current)) return 'superseded';
  if (current) return validationStatus;
  return validationStatus === 'failed' &&
    visibleInstance !== null &&
    visibleInstance === useProjectStore.getState().projectInstanceId
    ? 'failed'
    : 'superseded';
}

export function nativeProjectDiagnosticsSettled(): boolean {
  const status = currentNativeValidationStatus();
  return status === 'complete' || status === 'skipped-stage1' || status === 'failed';
}

function stopChecking() {
  clearTimeout(checkingTimer);
  checkingTimer = undefined;
  checking = false;
}

export function beginExplicitNativeValidation(): () => void {
  const token = Symbol();
  explicitChecks.set(token, useProjectStore.getState().projectInstanceId);
  notify();
  return () => {
    explicitChecks.delete(token);
    notify();
  };
}

export function useNativeValidationChecking(): boolean {
  useSyncExternalStore(
    subscribe,
    () => version,
    () => version,
  );
  const instance = useProjectStore.getState().projectInstanceId;
  return checking || (instance !== null && [...explicitChecks.values()].includes(instance));
}

function subscribe(listener: () => void) {
  listeners.add(listener);
  return () => {
    listeners.delete(listener);
  };
}

function workingFindings(reply: NativeProjectValidationResponse): ToolDiagnostic[] {
  return reply.diagnostics.map((diagnostic) => ({
    ...diagnostic,
    observedAgainst: 'working' as const,
  }));
}

function matches(
  reply: NativeProjectValidationResponse,
  current: NonNullable<ReturnType<typeof identity>>,
) {
  return (
    reply.projectSessionId === current.session &&
    reply.workingRevision === current.revision &&
    reply.projectionRevision === current.projection
  );
}

function publishStage1(reply: NativeProjectValidationResponse) {
  const current = identity();
  if (
    !current ||
    requested !== JSON.stringify(current) ||
    !matches(reply, current) ||
    validationStatus !== 'pending' ||
    reply.validationStatus !== 'pending'
  )
    return;
  const nextStage1 = workingFindings(reply);
  if (visibleInstance !== current.instance || !jsonValuesEqual(stage1, nextStage1)) {
    stage1 = nextStage1;
    diagnostics = mergeEditorValidationDiagnostics(stage1, downstream);
  }
  visibleInstance = current.instance;
  // A null projection is the initial Stage 1 publication, before the settle delay.
  if (reply.projectionId !== null && !checkingTimer && !checking) {
    checkingTimer = setTimeout(() => {
      checkingTimer = undefined;
      if (validationStatus !== 'pending' || requested !== JSON.stringify(identity())) return;
      checking = true;
      notify();
    }, 400);
  }
  notify();
}

export function failNativeProjectValidation(
  message: string,
  code = 'editor.native-validation.failed',
): void {
  generation++;
  requested = validationKey();
  validationStatus = 'failed';
  pending = null;
  stopChecking();
  visibleInstance = useProjectStore.getState().projectInstanceId;
  stage1 = [];
  downstream = [];
  diagnostics = [
    {
      code,
      severity: 'error',
      path: '/',
      category: 'Native authoring validation',
      message,
    },
  ];
  notify();
}

/** Native validation is read-only and pinned to both session and renderer projection. */
export function refreshNativeProjectDiagnostics(force = false): Promise<NativeValidationStatus> {
  const current = identity();
  const key = validationKey(current);
  if (!force && key === requested) return pending ?? Promise.resolve(validationStatus);
  requested = key;
  predictionKey = '';
  prediction = null;
  validationStatus = current ? 'pending' : 'superseded';
  stopChecking();
  stage1 = [];
  if (useProjectStore.getState().projectInstanceId !== visibleInstance) {
    diagnostics = [];
    downstream = [];
    visibleInstance = null;
    retainedComplete = null;
  }
  const token = ++generation;
  if (
    !current &&
    useProjectStore.getState().nativeSession &&
    useCommandStore.getState().nativeMutationFailure
  ) {
    failNativeProjectValidation(useCommandStore.getState().nativeMutationFailure!);
    return Promise.resolve('failed');
  }
  notify();
  if (!current) {
    pending = null;
    return Promise.resolve(validationStatus);
  }
  const retained = retainedComplete?.instance === current.instance ? retainedComplete : null;
  const includePrediction = predictionConsumers > 0;
  pending = Promise.resolve()
    .then(() =>
      includePrediction
        ? window.noveltea.nativeProjectValidate(
            current.session,
            current.revision,
            force,
            current.projection,
            retained?.id,
            true,
          )
        : window.noveltea.nativeProjectValidate(
            current.session,
            current.revision,
            force,
            current.projection,
            ...(retained ? [retained.id] : []),
          ),
    )
    .then((reply) => {
      if (token !== generation || key !== JSON.stringify(identity())) return 'superseded' as const;
      stopChecking();
      pending = null;
      if (
        !matches(reply, current) ||
        reply.validationStatus === 'pending' ||
        !reply.validationStatus
      ) {
        validationStatus = 'superseded';
        notify();
        return validationStatus;
      }
      if (reply.validationStatus === 'superseded') {
        validationStatus = 'superseded';
        notify();
        return validationStatus;
      }
      // These findings describe native acknowledged *working* authoring state.
      // They are not evidence that any particular unsaved edit caused the issue.
      if (
        reply.diagnosticsUnchanged &&
        (reply.validationStatus !== 'complete' ||
          !retained ||
          reply.diagnosticsId !== retained.id ||
          reply.diagnostics.length !== 0)
      )
        throw new Error('Native validation diagnostic identity mismatch.');
      const nextDiagnostics =
        reply.diagnosticsUnchanged && retained ? retained.diagnostics : workingFindings(reply);
      if (!jsonValuesEqual(diagnostics, nextDiagnostics)) diagnostics = nextDiagnostics;
      if (reply.validationStatus === 'complete') {
        retainedComplete = reply.diagnosticsId
          ? { id: reply.diagnosticsId, instance: current.instance, diagnostics }
          : null;
        const key = (item: ToolDiagnostic) =>
          JSON.stringify([item.code, item.path, item.severity, item.message]);
        const priorKeys = new Set(stage1.map(key));
        stage1 = [];
        downstream = [];
        for (const item of diagnostics) {
          (priorKeys.has(key(item)) ? stage1 : downstream).push(item);
        }
      } else {
        downstream = [];
        stage1 = diagnostics;
      }
      visibleInstance = current.instance;
      validationStatus = reply.validationStatus;
      if (includePrediction && reply.validationStatus === 'complete') {
        predictionKey = key;
        prediction = reply.prediction ?? null;
      }
      notify();
      return validationStatus;
    })
    .catch((error: unknown) => {
      if (token !== generation || key !== JSON.stringify(identity())) return 'superseded' as const;
      failNativeProjectValidation(error instanceof Error ? error.message : String(error));
      return 'failed' as const;
    });
  return pending;
}

/** Physical byte changes can invalidate downstream evidence without changing
 * a structured working revision. Use the ordinary settle path, not explicit
 * Validate's immediate scheduling. */
export function invalidateNativeProjectDiagnostics(): Promise<NativeValidationStatus> {
  requested = '';
  return refreshNativeProjectDiagnostics();
}

let consumers = 0;
let stop: (() => void) | null = null;
export function useNativeProjectDiagnostics(ownerPath?: string) {
  useSyncExternalStore(
    subscribe,
    () => version,
    () => version,
  );
  useEffect(() => {
    if (consumers++ === 0) {
      const synchronize = () => {
        void refreshNativeProjectDiagnostics();
      };
      const project = useProjectStore.subscribe(synchronize);
      const commands = useCommandStore.subscribe(synchronize);
      const validation = window.noveltea.onNativeProjectValidation?.(publishStage1);
      stop = () => {
        project();
        commands();
        validation?.();
      };
      synchronize();
    }
    return () => {
      if (--consumers === 0) {
        stop?.();
        stop = null;
        requested = '';
        diagnostics = [];
        stage1 = [];
        downstream = [];
        stopChecking();
        validationStatus = 'superseded';
        pending = null;
        visibleInstance = null;
        retainedComplete = null;
        generation++;
      }
    };
  }, []);
  const current = currentNativeProjectDiagnostics();
  return useMemo(
    () =>
      ownerPath
        ? current.filter((item) => item.path === ownerPath || item.path.startsWith(`${ownerPath}/`))
        : current,
    [current, ownerPath],
  );
}

/** The visible Prediction panel shares the existing admitted validation lane.
 * Mounting during an active validation waits for it rather than superseding it;
 * subsequent edits coalesce through the same revision-keyed scheduler. */
export function useNativeFlowPrediction(): FlowPredictionToolingProjection | null {
  useNativeProjectDiagnostics();
  useEffect(() => {
    predictionConsumers++;
    let mounted = true;
    const demand = () => {
      if (!mounted || !identity() || predictionKey === validationKey()) return;
      if (pending) {
        void pending.then(demand);
        return;
      }
      requested = '';
      void refreshNativeProjectDiagnostics();
    };
    demand();
    return () => {
      mounted = false;
      if (--predictionConsumers === 0) {
        predictionKey = '';
        prediction = null;
      }
    };
  }, []);
  return currentNativeValidationStatus() === 'complete' && predictionKey === validationKey()
    ? prediction
    : null;
}
