// Explicit opt-in certification trace. No Project content or source paths.
export function profileProjectEdit(phase: string, startedAt: number, bytes?: number): void {
  if (process.env.NOVELTEA_PROJECT_EDIT_PROFILE !== '1') return;
  try {
    process.stderr.write(
      '[project-edit-profile] ' +
        JSON.stringify({ phase, ms: performance.now() - startedAt, bytes }) +
        '\n',
    );
  } catch {
    // Profiling is not part of mutation or recovery authority.
  }
}
