import type { ProjectValidationDiagnostic } from './project-schema/project-diagnostic-projection';

/** Select warnings already reported by native preparation for UI acknowledgement. */
export function localizationWarningDiagnostics(
  diagnostics: readonly ProjectValidationDiagnostic[],
): ProjectValidationDiagnostic[] {
  return diagnostics.filter(
    (item) => item.severity === 'warning' && item.code.startsWith('localization.export.'),
  );
}
