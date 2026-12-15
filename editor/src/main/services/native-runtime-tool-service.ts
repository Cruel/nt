import type { PackageExportOptions, ToolDiagnostic } from '../../shared/editor-tooling';
import {
  invokeNovelTeaNativeOperation,
  resolveNovelTeaCliPath,
} from '../../shared/noveltea-cli-subprocess';
import { classifyProjectValidationDiagnostics } from '../../shared/project-schema/project-diagnostic-projection';
import {
  inspectMediaTool,
  installedMediaTool,
  runMediaPreparation,
} from './media-preparation-service';

export function checkMediaTools() {
  return inspectMediaTool(installedMediaTool(resolveNovelTeaCliPath()));
}

export function prepareMedia(args: readonly string[]) {
  return runMediaPreparation(installedMediaTool(resolveNovelTeaCliPath()), args);
}

export function prepareFocusedWorkingArtifact(
  payload: import('./native-focused-preview-preparation').FocusedHostPreparationRequest,
) {
  return invokeNovelTeaNativeOperation('prepare-focused-working', payload);
}

export async function compiledProjectFeatures(project: unknown): Promise<string[]> {
  const response = (await invokeNovelTeaNativeOperation('compiled-project-features', {
    project,
  })) as { ok?: unknown; requiredFeatures?: unknown; error?: unknown } | null;
  if (
    response?.ok !== true ||
    !Array.isArray(response.requiredFeatures) ||
    !response.requiredFeatures.every((feature): feature is string => typeof feature === 'string')
  ) {
    throw new Error(
      typeof response?.error === 'string'
        ? response.error
        : 'Native compiled project feature inspection failed.',
    );
  }
  return response.requiredFeatures;
}

export function exportPackage(
  project: unknown,
  outputPath: string,
  options?: PackageExportOptions,
) {
  return invokeNovelTeaNativeOperation('export-package', {
    project,
    outputPath,
    options: options ?? {},
  }).then((value) => normalizePackageToolResponse(value));
}

function normalizePackageToolResponse(value: unknown): unknown {
  if (!value || typeof value !== 'object' || Array.isArray(value)) return value;
  const record = value as Record<string, unknown>;
  if (!Array.isArray(record.diagnostics)) return value;
  const diagnostics = classifyProjectValidationDiagnostics(record.diagnostics as ToolDiagnostic[], {
    producer: 'package-publication',
  });
  return { ...record, diagnostics };
}
