import { useCallback, useEffect, useRef, useState } from 'react';
import { useBackgroundProcessingStore } from './background-processing-store';

type Status = import('../../shared/prepared-media-contracts').VideoPreparationStatus;

export function useVideoPreparation(
  sessionId: string | null | undefined,
  assetId: string | undefined,
  enabled: boolean,
  demand = false,
  revision?: string,
  settingsKey?: string,
) {
  const [status, setStatus] = useState<Status | null>(null);
  const [requested, setRequested] = useState(false);
  const previousIdentityRef = useRef<string>('');
  const request = useCallback(() => setRequested(true), []);
  const backgroundTask = useBackgroundProcessingStore((state) =>
    assetId ? state.snapshot.tasks.find((task) => task.assetId === assetId) : undefined,
  );

  useEffect(() => {
    setRequested(false);
  }, [sessionId, assetId]);

  useEffect(() => {
    const identity = `${sessionId ?? ''}:${assetId ?? ''}:${revision ?? ''}`;
    if (previousIdentityRef.current !== identity) {
      // Clear status on asset/session/source change, but keep the last valid picture
      // visible when only encoding settings changed for the same source revision.
      setStatus(null);
      previousIdentityRef.current = identity;
    }
    if (!enabled || !sessionId || !assetId) {
      setStatus(null);
      return;
    }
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
        if (next.state === 'queued' || next.state === 'preparing') {
          timer = setTimeout(update, 1000);
        }
      } catch {
        if (!cancelled) setStatus({ state: 'failed' });
      }
    };
    void update();
    return () => {
      cancelled = true;
      if (timer) clearTimeout(timer);
    };
  }, [sessionId, assetId, enabled, demand, requested, revision, settingsKey]);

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
