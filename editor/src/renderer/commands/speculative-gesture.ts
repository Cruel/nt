// Only a live pointer gesture is exclusive. Released gestures belong to their
// owning Save Unit until native acknowledgment, not to this active lock.
let activeCancellation: (() => void) | undefined;
const queues = new Set<SpeculativeQueue>();
let flushing = 0;

interface SpeculativeQueue {
  saveUnitId: string;
  pending(): boolean;
  flush(): Promise<void>;
  clear(reason?: string): void;
}

export function registerSpeculativeQueue(queue: SpeculativeQueue): () => void {
  queues.add(queue);
  return () => queues.delete(queue);
}

export function registerSpeculativeGesture(cancel: () => void): (() => void) | null {
  if (activeCancellation || flushing) return null;
  activeCancellation = cancel;
  return () => {
    if (activeCancellation === cancel) activeCancellation = undefined;
  };
}

export function cancelSpeculativeGesture(): void {
  const cancel = activeCancellation;
  activeCancellation = undefined;
  cancel?.();
}

export function hasReleasedSpeculativeGestures(saveUnitIds?: ReadonlySet<string>): boolean {
  return [...queues].some(
    (queue) => (!saveUnitIds || saveUnitIds.has(queue.saveUnitId)) && queue.pending(),
  );
}

export async function flushSpeculativeGestures(saveUnitIds?: ReadonlySet<string>): Promise<void> {
  ++flushing;
  try {
    cancelSpeculativeGesture();
    await Promise.all(
      [...queues]
        .filter((queue) => !saveUnitIds || saveUnitIds.has(queue.saveUnitId))
        .map((queue) => queue.flush()),
    );
  } finally {
    --flushing;
  }
}

export function clearSpeculativeGestures(reason?: string, saveUnitId?: string): void {
  cancelSpeculativeGesture();
  for (const queue of queues)
    if (!saveUnitId || queue.saveUnitId === saveUnitId) queue.clear(reason);
}
