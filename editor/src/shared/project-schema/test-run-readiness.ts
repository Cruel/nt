import type { ToolDiagnostic } from '../editor-tooling';

// Readiness is returned by the native Test catalog owner.
export type TestRunReadinessReason =
  | 'runnable'
  | 'not-runnable-invalid-test'
  | 'not-runnable-project-compilation-failed'
  | 'not-runnable-missing-runtime-support';

export interface TestRunReadiness {
  runnable: boolean;
  reason: TestRunReadinessReason;
  diagnostics: ToolDiagnostic[];
}
