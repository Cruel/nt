import type { PackageExportOptions, ToolDiagnostic } from '../../shared/editor-tooling';
import {
  videoCacheOperationResultSchema,
  type VideoCacheOperationResult,
} from '../../shared/video-cache-preferences';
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
  options?: { signal?: AbortSignal },
) {
  return invokeNovelTeaNativeOperation('prepare-focused-working', payload, {
    signal: options?.signal,
  });
}

export interface PreparedMediaCacheOperationPayload {
  projectRoot: string;
  budgetBytes?: number;
  protectedKeys?: readonly string[];
}

async function runPreparedMediaCacheOperation(
  operation:
    | 'inspect-prepared-media-cache'
    | 'clear-prepared-media-cache'
    | 'prune-prepared-media-cache'
    | 'reclaim-prepared-media-cache',
  payload: PreparedMediaCacheOperationPayload,
): Promise<VideoCacheOperationResult> {
  try {
    const raw = (await invokeNovelTeaNativeOperation(operation, {
      projectRoot: payload.projectRoot,
      ...(payload.budgetBytes !== undefined ? { budgetBytes: payload.budgetBytes } : {}),
      ...(payload.protectedKeys !== undefined ? { protectedKeys: payload.protectedKeys } : {}),
    })) as { ok?: unknown; stats?: unknown; error?: unknown } | null;
    if (raw?.ok === true) {
      return videoCacheOperationResultSchema.parse({ ok: true, stats: raw.stats });
    }
    return {
      ok: false,
      message:
        typeof raw?.error === 'string' ? raw.error : 'Prepared video cache operation failed.',
    };
  } catch (error) {
    return {
      ok: false,
      message: error instanceof Error ? error.message : 'Prepared video cache operation failed.',
    };
  }
}

export function inspectPreparedMediaCache(payload: PreparedMediaCacheOperationPayload) {
  return runPreparedMediaCacheOperation('inspect-prepared-media-cache', payload);
}

export function clearPreparedMediaCache(payload: PreparedMediaCacheOperationPayload) {
  return runPreparedMediaCacheOperation('clear-prepared-media-cache', payload);
}

export function prunePreparedMediaCache(payload: PreparedMediaCacheOperationPayload) {
  return runPreparedMediaCacheOperation('prune-prepared-media-cache', payload);
}

export function reclaimPreparedMediaCache(payload: PreparedMediaCacheOperationPayload) {
  return runPreparedMediaCacheOperation('reclaim-prepared-media-cache', payload);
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
