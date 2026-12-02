// One uncommitted viewport gesture at a time. History operations must cancel it
// synchronously, before they await field flushing or native command admission.
let activeCancellation: (() => void) | undefined;

export function registerSpeculativeGesture(cancel: () => void): (() => void) | null {
  if (activeCancellation) return null;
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
