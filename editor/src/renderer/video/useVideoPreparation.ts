import { useCallback, useEffect, useState } from 'react';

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
  return { status, request };
}
