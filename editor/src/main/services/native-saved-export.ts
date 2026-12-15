import { spawn } from 'node:child_process';
import { writeFileSync } from 'node:fs';
import { mkdtemp, rm, writeFile } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { createInterface } from 'node:readline';
import type { PackageExportResponse, ToolDiagnostic } from '../../shared/editor-tooling';
import { resolveNovelTeaCliPath } from '../../shared/noveltea-cli-subprocess';
import type {
  NativeProjectPlatformExportRequest,
  PlatformExportProgressEvent,
  PlatformStageResult,
} from '../../shared/project-schema/platform-export-contracts';
import { classifyProjectValidationDiagnostics } from '../../shared/project-schema/project-diagnostic-projection';
import { workingValidationFailureCode } from './working-validation-error';

export function isSupersededExportAssessmentError(error: unknown): boolean {
  return (
    error instanceof Error &&
    (error.message === 'Stale native Project export revision.' ||
      error.message ===
        'Native Project sources changed during export; retry with current sources.' ||
      error.message === 'Save or resolve all dirty Project and source files before exporting.' ||
      workingValidationFailureCode(error) === 'editor.native-validation.source-generation-unproved')
  );
}

interface NativeExportEnvelope extends Partial<Omit<PlatformStageResult, 'diagnostics'>> {
  success: boolean;
  exitCode: number;
  diagnostics: ToolDiagnostic[];
  native?: PackageExportResponse;
}

/** The child owns the staged artifact and final transaction. Only a small
 * authorization message crosses the interactive ProjectSession boundary. */
export async function invokeSavedNativeExport(
  projectRoot: string,
  args: readonly string[],
  authorizePublication: () => Promise<void>,
  options: {
    executable?: string;
    signal?: AbortSignal;
    onProgress?: (stage: string, message: string) => void;
  } = {},
): Promise<NativeExportEnvelope> {
  options.signal?.throwIfAborted();
  const controlDirectory = await mkdtemp(path.join(tmpdir(), 'noveltea-export-control-'));
  const cancellationPath = path.join(controlDirectory, 'cancel');
  try {
    return await new Promise((resolve, reject) => {
      options.signal?.throwIfAborted();
      const child = spawn(
        options.executable ?? resolveNovelTeaCliPath(),
        [
          '__editor-export',
          cancellationPath,
          '--no-daemon',
          '--json',
          '--project',
          projectRoot,
          ...args,
        ],
        { stdio: ['pipe', 'pipe', 'pipe'], windowsHide: true },
      );
      const lines = createInterface({ input: child.stdout });
      let envelope: NativeExportEnvelope | undefined;
      let authorizationFailure: unknown;
      let transportFailure: unknown;
      let authorizing = false;
      let authorized = false;
      let stderr = '';
      const failTransport = (error: unknown) => {
        if (transportFailure) return;
        transportFailure = error;
        if (!child.stdin.destroyed) child.stdin.end();
      };
      // Do not terminate the process: it owns a native publication journal.
      // A private marker works even on Windows, where Node signals terminate
      // the process rather than delivering a cooperative interrupt.
      const interrupt = () => {
        try {
          writeFileSync(cancellationPath, '', { flag: 'wx', mode: 0o600 });
        } catch (error) {
          failTransport(error);
        }
      };
      options.signal?.addEventListener('abort', interrupt, { once: true });
      child.stderr.setEncoding('utf8');
      child.stderr.on('data', (chunk: string) => {
        stderr = (stderr + chunk).slice(-8192);
      });
      child.stdin.on('error', failTransport);
      child.on('error', (error) => {
        options.signal?.removeEventListener('abort', interrupt);
        reject(error);
      });
      lines.on('line', (line) => {
        try {
          const value = JSON.parse(line);
          if (value.editorExport === 'progress') {
            options.onProgress?.(value.stage, value.message);
            return;
          }
          if (value.editorExport === 'authorize-publication') {
            if (authorizing || envelope) throw new Error('Unexpected native export authorization.');
            authorizing = true;
            void Promise.resolve()
              .then(async () => {
                options.signal?.throwIfAborted();
                await authorizePublication();
                options.signal?.throwIfAborted();
              })
              .then(
                () => {
                  authorizing = false;
                  authorized = true;
                  if (!child.stdin.destroyed) child.stdin.write('publish\n');
                },
                (error: unknown) => {
                  authorizing = false;
                  authorizationFailure = error;
                  if (!child.stdin.destroyed) child.stdin.end('reject\n');
                },
              );
            return;
          }
          if (
            envelope ||
            typeof value.success !== 'boolean' ||
            !Number.isInteger(value.exitCode) ||
            !Array.isArray(value.diagnostics)
          )
            throw new Error('Invalid native export response.');
          envelope = value as NativeExportEnvelope;
        } catch (error) {
          failTransport(error);
        }
      });
      child.on('close', (code) => {
        options.signal?.removeEventListener('abort', interrupt);
        lines.close();
        if (authorizationFailure) return reject(authorizationFailure);
        if (transportFailure) return reject(transportFailure);
        if (!envelope || code !== envelope.exitCode || (envelope.success && !authorized))
          return reject(
            new Error(stderr || 'Native export did not complete its publication contract.'),
          );
        resolve(envelope);
      });
    });
  } finally {
    await rm(controlDirectory, { recursive: true, force: true });
  }
}

const platformOperations = new Map<string, AbortController>();

export function cancelSavedPlatformExport(sessionId: string, operationId: string) {
  const controller = platformOperations.get(JSON.stringify([sessionId, operationId]));
  controller?.abort();
  return { cancelled: Boolean(controller) };
}

export async function exportSavedPlatform(
  sessionId: string,
  projectRoot: string,
  request: NativeProjectPlatformExportRequest,
  prepareFence: () => Promise<() => Promise<void>>,
  onProgress: (event: PlatformExportProgressEvent) => void,
  invoke = invokeSavedNativeExport,
): Promise<PlatformStageResult> {
  const operationId = request.operationId ?? 'native-platform-export';
  const key = JSON.stringify([sessionId, operationId]);
  if (platformOperations.has(key)) throw new Error('Platform export is already running.');
  const controller = new AbortController();
  platformOperations.set(key, controller);
  let configDirectory: string | undefined;
  try {
    const authorize = await prepareFence();
    controller.signal.throwIfAborted();
    configDirectory = await mkdtemp(path.join(tmpdir(), 'noveltea-export-'));
    const configPath = path.join(configDirectory, 'config.json');
    const { signing, ...toolchains } = request.localState ?? {};
    await writeFile(
      configPath,
      JSON.stringify({
        format: 'noveltea.editor-export-local-state',
        toolchains,
        ...(signing ? { signing } : {}),
      }),
      { mode: 0o600 },
    );
    const result = await invoke(
      projectRoot,
      [
        'platform',
        'export',
        '--output',
        request.outputDirectory,
        '--profile',
        request.profileId,
        '--config',
        configPath,
        ...(request.templateToken ? ['--template', request.templateToken.replace('/', '@')] : []),
        ...(request.checkOnly ? ['--check'] : []),
        ...(request.force ? ['--force'] : []),
        ...(request.sign ? ['--sign'] : []),
        ...(request.allowUntrustedTemplate ? ['--allow-untrusted-template'] : []),
        ...(request.allowIdentityChange ? ['--allow-identity-change'] : []),
        ...(request.allowLocalizationWarnings ? ['--allow-localization-warnings'] : []),
      ],
      authorize,
      {
        signal: controller.signal,
        onProgress: (stage, message) =>
          onProgress({
            operationId,
            stage:
              stage === 'packaging' || stage === 'signing'
                ? 'finalizing'
                : (stage as PlatformExportProgressEvent['stage']),
            message,
          }),
      },
    );
    return {
      ...result,
      ok: result.success,
      cancelled: result.cancelled ?? false,
      operationId,
      diagnostics: classifyProjectValidationDiagnostics(result.diagnostics, {
        producer: 'platform-export',
      }),
    };
  } catch (error) {
    if (!controller.signal.aborted) throw error;
    return { ok: false, success: false, cancelled: true, operationId, diagnostics: [] };
  } finally {
    platformOperations.delete(key);
    if (configDirectory) await rm(configDirectory, { recursive: true, force: true });
  }
}

export async function exportSavedRuntimePackage(
  projectRoot: string,
  outputPath: string,
  allowLocalizationWarnings: boolean,
  authorizePublication: () => Promise<void>,
  invoke = invokeSavedNativeExport,
): Promise<PackageExportResponse> {
  const result = await invoke(
    projectRoot,
    [
      'package',
      'export',
      '--output',
      outputPath,
      ...(allowLocalizationWarnings ? ['--allow-localization-warnings'] : []),
    ],
    authorizePublication,
  );
  return {
    ok: result.success,
    success: result.success,
    diagnostics: result.diagnostics,
    ...(result.success && result.native
      ? {
          manifest: result.native.manifest,
          byteCount: result.native.byteCount,
          checksums: result.native.checksums,
        }
      : {}),
  };
}
