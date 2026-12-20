import { useCallback, useEffect, useState } from 'react';
import { useBackgroundProcessingStore } from './background-processing-store';

type Status = import('../../shared/prepared-media-contracts').VideoPreparationStatus;

export function useVideoPreparation(
  sessionId: string | null | undefined,
  assetId: string | undefined,
  enabled: boolean,
  demand = false,
  revision?: string,
) {
  const [status, setStatus] = useState<Status | null>(null);
  const [requested, setRequested] = useState(false);
  const request = useCallback(() => setRequested(true), []);
  const backgroundTask = useBackgroundProcessingStore((state) =>
    assetId ? state.snapshot.tasks.find((task) => task.assetId === assetId) : undefined,
  );

  useEffect(() => {
    setRequested(false);
  }, [sessionId, assetId]);

  useEffect(() => {
    setStatus(null);
    if (!enabled || !sessionId || !assetId) return;
    let cancelled = false;
    let timer: ReturnType<typeof setTimeout> | undefined;
    const update = async () => {
      try {
        const next = await window.noveltea.videoPreparationStatus(
          sessionId,
          assetId,
          demand || requested,
        );
        if (cancelled) return;
        setStatus(next);
        if (next.state === 'queued' || next.state === 'preparing') timer = setTimeout(update, 1000);
      } catch {
        if (!cancelled) setStatus({ state: 'failed' });
      }
    };
    void update();
    return () => {
      cancelled = true;
      if (timer) clearTimeout(timer);
    };
  }, [sessionId, assetId, enabled, demand, requested, revision]);

  useEffect(() => {
    if (!enabled || !backgroundTask) return;
    if (revision && backgroundTask.revision !== revision) return;
    setStatus((current) => {
      const nextState = backgroundTask.state === 'paused' ? 'queued' : backgroundTask.state;
      return {
        ...current,
        state: nextState,
        phase: backgroundTask.phase,
        progress: backgroundTask.progress,
        elapsedMs: backgroundTask.elapsedMs,
        failureKind: backgroundTask.failureKind,
        message: backgroundTask.message,
      };
    });
  }, [enabled, backgroundTask, revision]);

  const cancel = useCallback(async () => {
    if (!sessionId || !assetId) return;
    const next = await window.noveltea.cancelVideoPreparation(sessionId, assetId);
    setStatus(next);
  }, [sessionId, assetId]);

  const resume = useCallback(async () => {
    if (!sessionId || !assetId) return;
    const next = await window.noveltea.resumeVideoPreparation(sessionId, assetId);
    setStatus(next);
  }, [sessionId, assetId]);

  const retry = useCallback(async () => {
    if (!sessionId || !assetId) return;
    const next = await window.noveltea.retryVideoPreparation(sessionId, assetId);
    setStatus(next);
  }, [sessionId, assetId]);

  return { status, request, cancel, resume, retry };
}
