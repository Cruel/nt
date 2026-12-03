import type { StageViewportEvent } from '../../shared/preview-protocol';

const listeners = new Map<string, (event: StageViewportEvent) => boolean | void>();

export function subscribeStageViewportEvents(
  routeId: string,
  listener: (event: StageViewportEvent) => boolean | void,
) {
  listeners.set(routeId, listener);
  return () => {
    if (listeners.get(routeId) === listener) listeners.delete(routeId);
  };
}

export function dispatchStageViewportEvent(routeId: string, event: StageViewportEvent): boolean {
  return event.routeId === routeId && listeners.get(routeId)?.(event) === true;
}
