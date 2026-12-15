import { useCommandStore } from '@/commands/command-store';
import { useProjectStore } from '@/project/project-store';
import { useWorkspaceStore } from '@/stores/workspace-store';
import { useBottomPanelStore } from '@/workbench/bottom-panel-store';
import {
  buildEditorProjectStateSnapshot,
  setLoadedEditorProjectState,
} from '@/workbench/project-editor-state';
import type { AuthoringProject } from '../../shared/project-schema/authoring-project';
import { projectSettingsFromProject } from '../../shared/project-schema/authoring-project-settings';
import { editorProjectStateSchema } from '../../shared/project-schema/editor-project-state';
import type {
  PlatformExportProfile,
  PlatformStageResult,
  ProjectPlatformExportRequest,
} from '../../shared/project-schema/platform-export-contracts';
import {
  classifyProjectValidationDiagnostics,
  collectProjectValidationDiagnostics,
  createPlatformExportValidationDiagnostic,
} from '../../shared/project-schema/project-diagnostic-projection';
import {
  emptyPackageExportResult,
  usePackageExportStore,
  type PackageExportWorkflowResult,
} from './package-export-store';

function platformStageDiagnostics(result: PlatformStageResult) {
  return collectProjectValidationDiagnostics(
    classifyProjectValidationDiagnostics(
      result.diagnostics.map((diagnostic) => ({
        ...diagnostic,
        category: diagnostic.category ?? `platform:${diagnostic.code}`,
      })),
      { producer: 'platform-export' },
    ),
  );
}

export function cancelPlatformStageWorkflow(operationId: string) {
  const projectSessionId = useProjectStore.getState().projectSessionId;
  return projectSessionId
    ? window.noveltea.cancelPlatformExport(projectSessionId, operationId)
    : Promise.resolve({ cancelled: false });
}

async function recordSuccessfulExportIdentity(
  project: AuthoringProject,
  profile: PlatformExportProfile,
  expectedSessionId: string,
) {
  const projectState = useProjectStore.getState();
  const liveProject = projectState.document as AuthoringProject | null;
  // Native publication has already recorded the identity in the exported
  // Project's sidecar. Never copy it into another Project after a handoff.
  if (projectState.projectSessionId !== expectedSessionId) return null;
  if (!liveProject || !projectState.projectFilePath) {
    return createPlatformExportValidationDiagnostic({
      code: 'platform-export.identity-history.project-file-required',
      severity: 'warning',
      category: 'Export identity history',
      path: '/editor/lastSuccessfulPlatformExportIdentity',
      message:
        'The successful export identity could not be recorded because the project has no saved project file.',
      ownerPaths: ['/editor/lastSuccessfulPlatformExportIdentity'],
    });
  }
  const exportedSettings = projectSettingsFromProject(project);
  const applicationId =
    profile.target === 'android'
      ? (exportedSettings.app.android.applicationId ?? exportedSettings.app.applicationId)
      : exportedSettings.app.applicationId;
  const snapshot = buildEditorProjectStateSnapshot();
  const editorState = editorProjectStateSchema.parse(
    JSON.parse(
      JSON.stringify({
        ...snapshot,
        lastSuccessfulPlatformExportIdentity: {
          applicationId,
          saveNamespace: exportedSettings.app.saveNamespace,
          completedAt: new Date().toISOString(),
        },
      }),
    ),
  );
  const result = await window.noveltea
    .saveProjectEditorMetadata(expectedSessionId, editorState, {})
    .catch((error: unknown) => ({
      success: false as const,
      error: error instanceof Error ? error.message : String(error),
    }));
  if (useProjectStore.getState().projectSessionId !== expectedSessionId) return null;
  if (!result.success) {
    return createPlatformExportValidationDiagnostic({
      code: 'platform-export.identity-history.write-failed',
      severity: 'warning',
      category: 'Export identity history',
      path: '/editor/lastSuccessfulPlatformExportIdentity',
      message: result.error ?? 'The successful export identity metadata could not be saved.',
      ownerPaths: ['/editor/lastSuccessfulPlatformExportIdentity'],
    });
  }
  const persisted = result.editorState ?? editorState;
  setLoadedEditorProjectState(persisted);
  useProjectStore.getState().markEditorMetadataPersisted(persisted);
  return null;
}

export async function runProjectPlatformExportWorkflow(
  request: ProjectPlatformExportRequest,
  profile: PlatformExportProfile,
): Promise<PlatformStageResult> {
  const store = usePackageExportStore.getState();
  const workspace = useWorkspaceStore.getState();
  const exportSessionId = useProjectStore.getState().projectSessionId;
  store.start();
  store.setStage('validating');
  workspace.setStatusMessage(`Validating ${profile.label}`);
  const removeProgressListener = window.noveltea.onPlatformExportProgress((progress) => {
    if (progress.operationId !== request.operationId) return;
    store.setStage(progress.stage);
    workspace.setStatusMessage(progress.message);
  });
  let staged: PlatformStageResult;
  try {
    if (!request.project || !request.projectRoot) {
      staged = {
        ok: false,
        success: false,
        cancelled: false,
        operationId: request.operationId ?? 'platform-export',
        diagnostics: [
          createPlatformExportValidationDiagnostic({
            code: 'platform-export.current-project-required',
            severity: 'error',
            path: '/project',
            message:
              'The current in-memory project and project root are required for editor platform export.',
          }),
        ],
      };
    } else {
      const projectSessionId = exportSessionId;
      if (!projectSessionId)
        throw new Error('Native platform export requires an active Project session.');
      const expectedRevision = useCommandStore.getState().nativeWorkingRevision;
      const {
        projectPath: _projectPath,
        projectRoot: _projectRoot,
        project: _project,
        preparedRuntimeArtifact: _artifact,
        runtimeOptions: _runtimeOptions,
        ...ipcRequest
      } = request;
      try {
        if (expectedRevision === null)
          throw new Error('Native platform export requires a current Project revision.');
        staged = await window.noveltea.exportProjectToPlatform(projectSessionId, {
          ...ipcRequest,
          expectedRevision,
        });
      } catch (error) {
        staged = {
          ok: false,
          success: false,
          cancelled: false,
          operationId: request.operationId ?? 'native-platform-export',
          diagnostics: [
            createPlatformExportValidationDiagnostic({
              code: 'platform-export.native-admission-failed',
              severity: 'error',
              path: '/project',
              message: error instanceof Error ? error.message : String(error),
            }),
          ],
        };
      }
    }
  } finally {
    removeProgressListener();
  }
  if (staged.success && !request.checkOnly && request.project && exportSessionId) {
    const metadataDiagnostic = await recordSuccessfulExportIdentity(
      request.project as AuthoringProject,
      profile,
      exportSessionId,
    );
    if (metadataDiagnostic) {
      staged = {
        ...staged,
        diagnostics: collectProjectValidationDiagnostics(staged.diagnostics, [metadataDiagnostic]),
      };
    }
  }
  const result: PackageExportWorkflowResult = {
    ...emptyPackageExportResult(staged.success ? 'complete' : 'failed'),
    ok: staged.ok,
    success: staged.success,
    profile: null,
    platformProfile: profile,
    outputPath: staged.outputDirectory ?? request.outputDirectory,
    diagnostics: platformStageDiagnostics(staged),
    platformStageResult: staged,
  };
  store.finish(result);
  workspace.setLastExportResult(result);
  workspace.setStatusMessage(
    staged.cancelled
      ? 'Platform export cancelled'
      : staged.success
        ? `Exported ${profile.label}`
        : 'Platform export failed',
  );
  workspace.addTimelineEntry({
    source: 'export',
    message: staged.success
      ? `Exported ${profile.label}`
      : staged.cancelled
        ? 'Platform export cancelled'
        : 'Platform export failed',
    detail: result,
  });
  useBottomPanelStore.getState().setActivePanelId('package-export');
  return staged;
}
