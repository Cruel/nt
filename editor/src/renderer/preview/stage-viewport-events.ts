import type { StageViewportEvent } from '../../shared/preview-protocol';

const listeners = new Map<string, (event: StageViewportEvent) => void>();

export function subscribeStageViewportEvents(
  routeId: string,
  listener: (event: StageViewportEvent) => void,
) {
  listeners.set(routeId, listener);
  return () => {
    if (listeners.get(routeId) === listener) listeners.delete(routeId);
  };
}

export function dispatchStageViewportEvent(routeId: string, event: StageViewportEvent): void {
  if (event.routeId === routeId) listeners.get(routeId)?.(event);
}
