import type { ProjectValidationDiagnostic } from './project-schema/project-diagnostic-projection';

/** Main's preview-server registration projects physical package sources into
 * opaque, project-relative fetch identities before returning them to Play. */
export type EditorPreviewRuntimePreparationResult =
  | {
      status: 'prepared';
      artifactHandle: string;
      sourceFingerprint: string;
      diagnostics: import('./working-validation-worker-contract').WorkingRuntimeArtifactLease['diagnostics'];
    }
  | { status: 'blocked'; diagnostics: ProjectValidationDiagnostic[] };
