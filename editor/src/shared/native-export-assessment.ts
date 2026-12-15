import type { ProjectValidationDiagnostic } from './project-schema/project-diagnostic-projection';
import type { NativeExportSummary } from './working-validation-worker-contract';

/** Only readiness evidence crosses the editor IPC boundary, not a compiled
 * Project, a resource inventory, or package writer options. */
export interface NativeExportAssessment extends Partial<NativeExportSummary> {
  sourceFingerprint: string;
  diagnostics: ProjectValidationDiagnostic[];
  runtimeDiagnostics: ProjectValidationDiagnostic[];
  runtimeBlockers: ProjectValidationDiagnostic[];
}

export type NativeExportAssessmentResult =
  | { status: 'prepared' | 'blocked'; assessment: NativeExportAssessment }
  | { status: 'cancelled' }
  | { status: 'needs-save'; dirtyOwners: string[] }
  | { status: 'superseded' };
