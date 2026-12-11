import type { StageViewportEvent } from '../../shared/preview-protocol';

type Listener = (event: StageViewportEvent) => boolean | void;
const listeners = new Map<string, Set<Listener>>();

export function subscribeStageViewportEvents(
  routeId: string,
  listener: (event: StageViewportEvent) => boolean | void,
) {
  const group = listeners.get(routeId) ?? new Set<Listener>();
  group.add(listener);
  listeners.set(routeId, group);
  return () => {
    group.delete(listener);
    if (!group.size && listeners.get(routeId) === group) listeners.delete(routeId);
  };
}

export function dispatchStageViewportEvent(routeId: string, event: StageViewportEvent): boolean {
  if (event.routeId !== routeId) return false;
  let handled = false;
  for (const listener of listeners.get(routeId) ?? []) if (listener(event) === true) handled = true;
  return handled;
}
