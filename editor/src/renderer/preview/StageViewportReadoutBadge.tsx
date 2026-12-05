import { useEffect, useState } from 'react';
import type { StageViewportDragEvent } from '../../shared/preview-protocol';
import { subscribeStageViewportEvents } from './stage-viewport-events';

/** Presentation only: the native gesture owns all geometry and constraints. */
export function StageViewportReadoutBadge({
  routeId,
  configurationId,
}: {
  routeId: string;
  configurationId: string;
}) {
  const [active, setActive] = useState<StageViewportDragEvent | null>(null);
  useEffect(() => {
    setActive(null);
    return subscribeStageViewportEvents(routeId, (event) => {
      if (event.type !== 'stage-viewport-drag' || event.configurationId !== configurationId) return;
      setActive((previous) => {
        if (event.phase === 'begin') return event;
        if (previous?.dragId !== event.dragId) return previous;
        if (event.phase === 'cancel' || event.phase === 'release') return null;
        return {
          ...event,
          handle: event.handle ?? previous.handle,
          deltaSummary: event.deltaSummary ?? previous.deltaSummary,
          localFallback: event.localFallback ?? previous.localFallback,
        };
      });
    });
  }, [configurationId, routeId]);
  if (!active || active.configurationId !== configurationId) return null;
  return (
    <div
      data-stage-viewport-readout
      className="pointer-events-none absolute bottom-3 left-3 flex flex-col gap-0.5 rounded bg-popover/95 px-2 py-1 text-xs text-popover-foreground shadow-md"
    >
      <span className="font-medium">{active.handle ?? 'Transform'}</span>
      {active.deltaSummary && <span className="tabular-nums">{active.deltaSummary}</span>}
      {active.localFallback && <span>Local — exact TRS fallback</span>}
    </div>
  );
}
