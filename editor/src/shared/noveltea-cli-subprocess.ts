import { spawn } from 'node:child_process';
import { existsSync } from 'node:fs';
import { mkdtemp, open, readFile, rm, writeFile } from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import type { ToolingActivityRecord } from './tooling-activity';

const MAX_TOOL_INPUT_BYTES = 32 * 1024 * 1024;
let nativeInvocationSequence = 0;
let nativeInvocationObserver: ((record: ToolingActivityRecord) => void) | null = null;

export function setNovelTeaNativeOperationObserver(
  observer: ((record: ToolingActivityRecord) => void) | null,
) {
  nativeInvocationObserver = observer;
}

function nativeOperationDetail(command: string, payload: unknown): string | undefined {
  if (!payload || typeof payload !== 'object') return undefined;
  const record = payload as Record<string, unknown>;
  if (command === 'compile-shaders') {
    const shaderProject = record.shaderProject as
      | { programs?: Record<string, unknown> }
      | undefined;
    const options = record.options as { shaderVariants?: unknown[] } | undefined;
    return `programs=${Object.keys(shaderProject?.programs ?? {}).length} variants=${options?.shaderVariants?.length ?? 0}`;
  }
  const keys = Object.keys(record);
  return keys.length > 0
    ? `keys=${keys.slice(0, 8).join(',')}${keys.length > 8 ? ',…' : ''}`
    : undefined;
}

function electronRuntimeState(): { packaged: boolean; resourcesPath?: string } {
  const runtime = process as NodeJS.Process & {
    defaultApp?: boolean;
    resourcesPath?: string;
  };
  const electron = typeof process.versions.electron === 'string';
  return {
    packaged: electron && runtime.defaultApp !== true && !!runtime.resourcesPath,
    resourcesPath: runtime.resourcesPath,
  };
}

function cliName() {
  return process.platform === 'win32' ? 'noveltea.exe' : 'noveltea';
}

function repoRootCandidates() {
  const cwd = process.cwd();
  const runtime = electronRuntimeState();
  return [
    path.resolve(cwd, '..'),
    path.resolve(cwd),
    ...(runtime.resourcesPath
      ? [path.resolve(runtime.resourcesPath, '..'), path.resolve(runtime.resourcesPath, '..', '..')]
      : []),
  ];
}

export function resolveNovelTeaCliPath(): string {
  if (process.env.NOVELTEA_CLI) return process.env.NOVELTEA_CLI;

  const runtime = electronRuntimeState();
  if (runtime.packaged && runtime.resourcesPath) {
    return path.join(runtime.resourcesPath, 'bin', cliName());
  }

  const platform =
    process.platform === 'win32' ? 'windows' : process.platform === 'darwin' ? 'macos' : 'linux';
  const relativeCandidates = [path.join('build', 'cli', platform, cliName())];
  for (const root of repoRootCandidates()) {
    for (const relative of relativeCandidates) {
      const candidate = path.resolve(root, relative);
      if (existsSync(candidate)) return candidate;
    }
  }

  return path.resolve(process.cwd(), '..', 'build', 'cli', platform, cliName());
}

export interface NovelTeaNativeOperationOptions {
  signal?: AbortSignal;
  priority?: 'low' | 'below-normal' | 'normal';
  onProgress?: (update: { phase: string; progress?: number }) => void;
}

function osPriorityFor(priority: 'low' | 'below-normal' | 'normal'): number {
  if (priority === 'low') return os.constants.priority.PRIORITY_LOW;
  if (priority === 'below-normal') return os.constants.priority.PRIORITY_BELOW_NORMAL;
  return os.constants.priority.PRIORITY_NORMAL;
}

function killChildProcessGroup(
  child: ReturnType<typeof spawn>,
  signal: NodeJS.Signals = 'SIGTERM',
) {
  if (!child.pid) return;
  if (process.platform !== 'win32') {
    try {
      process.kill(-child.pid, signal);
      return;
    } catch {
      /* Fall back to direct child kill if process group already exited. */
    }
  }
  try {
    child.kill(signal);
  } catch {
    /* Ignore already-exited processes. */
  }
}

export async function invokeNovelTeaNativeOperation(
  command: string,
  payload: unknown,
  options?: NovelTeaNativeOperationOptions,
): Promise<unknown> {
  if (options?.signal?.aborted) {
    throw new Error('Video preparation was cancelled.');
  }
  const invocationId = `native-${++nativeInvocationSequence}`;
  const startedAt = Date.now();
  const report = (status: ToolingActivityRecord['status'], detail?: string) =>
    nativeInvocationObserver?.({
      id: invocationId,
      layer: 'native',
      operation: command,
      status,
      startedAt,
      durationMs: Math.max(0, Date.now() - startedAt),
      detail: detail ?? nativeOperationDetail(command, payload),
    });
  const inputRoot = await mkdtemp(path.join(os.tmpdir(), 'noveltea-native-input-'));
  const inputPath = path.join(inputRoot, 'request.json');
  const supportsCancelMarker =
    command === 'prepare-import-video' ||
    command === 'prepare-export-video' ||
    command === 'prepare-focused-working';
  const cancelMarkerPath =
    supportsCancelMarker && options?.signal ? path.join(inputRoot, 'cancel.marker') : undefined;
  const effectivePayload =
    cancelMarkerPath && payload && typeof payload === 'object' && !Array.isArray(payload)
      ? { ...(payload as Record<string, unknown>), cancelMarkerPath }
      : (payload ?? {});
  const input = JSON.stringify(effectivePayload);
  if (Buffer.byteLength(input, 'utf8') > MAX_TOOL_INPUT_BYTES) {
    await rm(inputRoot, { recursive: true, force: true });
    return Promise.reject(new Error('Editor tool payload is too large.'));
  }

  let inputFile: Awaited<ReturnType<typeof open>> | undefined;
  try {
    await writeFile(inputPath, input, { encoding: 'utf8', mode: 0o600 });
    const bridge = process.env.NOVELTEA_NATIVE_TOOL_BRIDGE;
    if (bridge) {
      const responsePath = path.join(inputRoot, 'response.json');
      const result = await new Promise<{ code: number | null; stderr: string }>(
        (resolve, reject) => {
          const child = spawn(bridge, [command, inputPath, responsePath], {
            stdio: ['ignore', 'ignore', 'pipe'],
            windowsHide: true,
          });
          let stderr = '';
          child.stderr?.setEncoding('utf8');
          child.stderr?.on('data', (chunk: string) => {
            stderr += chunk;
          });
          child.on('error', reject);
          child.on('close', (code) => resolve({ code, stderr }));
        },
      );
      if (result.code !== 0)
        throw new Error(
          result.stderr ||
            `NovelTea native tooling bridge failed with exit code ${result.code ?? 'unknown'}.`,
        );
      const response = await readFile(responsePath, 'utf8');
      const parsed = JSON.parse(response) as unknown;
      report('success');
      return parsed;
    }
    inputFile = await open(inputPath, 'r');
    const result = await new Promise((resolve, reject) => {
      const detached =
        process.platform !== 'win32' &&
        (command === 'prepare-import-video' ||
          command === 'prepare-export-video' ||
          command === 'prepare-focused-working');
      // Use a private regular file so the standalone native bridge receives a seekable, portable
      // stdin payload instead of depending on child-process pipe behavior.
      const child = spawn(resolveNovelTeaCliPath(), ['__editor-native', command], {
        stdio: [inputFile!.fd, 'pipe', 'pipe'],
        windowsHide: true,
        detached,
      });
      const effectivePriority =
        options?.priority ?? (command === 'prepare-import-video' ? 'below-normal' : undefined);
      if (effectivePriority && child.pid) {
        try {
          os.setPriority(child.pid, osPriorityFor(effectivePriority));
        } catch {
          /* Some hosts disallow changing the scheduling priority. */
        }
      }
      if (!child.stdout || !child.stderr) {
        killChildProcessGroup(child, 'SIGKILL');
        reject(new Error('NovelTea native operation did not expose output pipes.'));
        return;
      }
      const childStdout = child.stdout;
      const childStderr = child.stderr;
      let stdout = '';
      let stderr = '';
      let stderrRemainder = '';
      let killTimer: ReturnType<typeof setTimeout> | undefined;
      const onAbort = () => {
        if (cancelMarkerPath) {
          void writeFile(cancelMarkerPath, '1', { encoding: 'utf8', mode: 0o600 }).catch(
            () => undefined,
          );
        }
        killChildProcessGroup(child, 'SIGTERM');
        killTimer = setTimeout(() => killChildProcessGroup(child, 'SIGKILL'), 750);
      };
      if (options?.signal) {
        if (options.signal.aborted) onAbort();
        else options.signal.addEventListener('abort', onAbort, { once: true });
      }
      const timer = setTimeout(
        () => {
          killChildProcessGroup(child, 'SIGKILL');
          reject(new Error('NovelTea native operation timed out.'));
        },
        command === 'alpha-encode' ||
          command === 'prepare-import-video' ||
          command === 'prepare-export-video' ||
          command === 'prepare-focused-working'
          ? 15 * 60_000
          : 30_000,
      );

      childStdout.setEncoding('utf8');
      childStderr.setEncoding('utf8');
      childStdout.on('data', (chunk: string) => {
        stdout += chunk;
        if (
          Buffer.byteLength(stdout, 'utf8') >
          (command === 'alpha-encode' ? 32 : 16) * 1024 * 1024
        )
          killChildProcessGroup(child, 'SIGKILL');
      });
      childStderr.on('data', (chunk: string) => {
        if (!options?.onProgress) {
          stderr += chunk;
          return;
        }
        stderrRemainder += chunk;
        const lines = stderrRemainder.split('\n');
        stderrRemainder = lines.pop() ?? '';
        for (const line of lines) {
          if (line.startsWith('NOVELTEA_MEDIA_PROGRESS ')) {
            try {
              const parsed = JSON.parse(line.slice('NOVELTEA_MEDIA_PROGRESS '.length)) as {
                phase?: unknown;
                progress?: unknown;
              };
              if (typeof parsed.phase === 'string') {
                options.onProgress({
                  phase: parsed.phase,
                  progress: typeof parsed.progress === 'number' ? parsed.progress : undefined,
                });
              }
              continue;
            } catch {
              /* Ignore malformed progress lines. */
            }
          }
          stderr += `${line}\n`;
        }
      });
      const cleanupListeners = () => {
        clearTimeout(timer);
        if (killTimer) clearTimeout(killTimer);
        options?.signal?.removeEventListener('abort', onAbort);
      };
      child.on('error', (error) => {
        cleanupListeners();
        reject(error);
      });
      child.on('close', (code) => {
        cleanupListeners();
        if (stderrRemainder) stderr += stderrRemainder;
        let parsed: unknown = null;
        try {
          parsed = stdout ? JSON.parse(stdout) : null;
        } catch (parseError) {
          if (options?.signal?.aborted) {
            reject(new Error('Video preparation was cancelled.'));
            return;
          }
          reject(
            new Error(
              `NovelTea native operation returned invalid JSON.${stderr ? ` stderr: ${stderr}` : ''} ${String(parseError)}`,
            ),
          );
          return;
        }

        if (code !== 0 && !parsed) {
          if (options?.signal?.aborted) {
            reject(new Error('Video preparation was cancelled.'));
            return;
          }
          reject(
            new Error(
              stderr || `NovelTea native operation failed with exit code ${code ?? 'unknown'}.`,
            ),
          );
          return;
        }
        if (stderr) process.stderr.write(stderr);
        resolve(parsed);
      });
    });
    report('success');
    return result;
  } catch (error) {
    report('error', error instanceof Error ? error.message : String(error));
    throw error;
  } finally {
    await inputFile?.close().catch(() => undefined);
    await rm(inputRoot, { recursive: true, force: true });
  }
}
