import type { StageViewportDragEvent } from '../../shared/preview-protocol';

const listeners = new Map<string, (event: StageViewportDragEvent) => void>();

export function subscribeStageViewportEvents(
  routeId: string,
  listener: (event: StageViewportDragEvent) => void,
) {
  listeners.set(routeId, listener);
  return () => {
    if (listeners.get(routeId) === listener) listeners.delete(routeId);
  };
}

export function dispatchStageViewportEvent(routeId: string, event: StageViewportDragEvent): void {
  if (event.routeId === routeId) listeners.get(routeId)?.(event);
}
