/** Electron's before-quit handler is synchronous. Prevent every quit attempt
 * until the one owned asynchronous shutdown has actually settled. */
export function createNativeEditorQuitDrain(
  drain: () => Promise<void>,
  resumeQuit: () => void,
  report: (error: unknown) => void,
) {
  let draining = false;
  let drained = false;
  return (event: { preventDefault(): void }): boolean => {
    if (drained) return true;
    event.preventDefault();
    if (!draining) {
      draining = true;
      void Promise.resolve()
        .then(drain)
        .catch(report)
        .finally(() => {
          drained = true;
          resumeQuit();
        });
    }
    return false;
  };
}
