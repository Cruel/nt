import { execFile } from 'node:child_process';
import { promisify } from 'node:util';

const execute = promisify(execFile);

/** Read-only host probes for template and toolchain UI. Export publication
 * itself is performed by the native CLI, never by this adapter. */
export async function runPlatformProcess(
  command: string,
  args: string[],
  options: {
    cwd?: string;
    env?: Record<string, string | undefined>;
    maxBuffer?: number;
  } = {},
): Promise<{ stdout: string; stderr: string }> {
  const { stdout, stderr } = await execute(command, args, {
    ...options,
    encoding: 'utf8',
    windowsHide: true,
  });
  return { stdout, stderr };
}
