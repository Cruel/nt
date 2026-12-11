import { spawn } from 'node:child_process';
import path from 'node:path';
import { resolveNovelTeaCliPath } from '../../shared/noveltea-cli-subprocess';
import type { ToolDiagnostic } from '../../shared/editor-tooling';

export interface NativeCliValidation {
  success: boolean;
  diagnostics: ToolDiagnostic[];
  exitCode: number;
}

export async function runNativeValidation(projectRoot: string): Promise<NativeCliValidation> {
  const executable = resolveNovelTeaCliPath();
  const args = ['--no-daemon', '--json', '--project', projectRoot, 'validate'];
  const output = await new Promise<string>((resolve, reject) => {
    const child = spawn(executable, args, {
      windowsHide: true,
      stdio: ['ignore', 'pipe', 'pipe'],
      timeout: 120_000,
    });
    let stdout = '';
    let stderr = '';
    child.stdout.setEncoding('utf8');
    child.stderr.setEncoding('utf8');
    child.stdout.on('data', (chunk: string) => {
      stdout += chunk;
      if (stdout.length > 16 * 1024 * 1024) child.kill();
    });
    child.stderr.on('data', (chunk: string) => {
      stderr = (stderr + chunk).slice(-4096);
    });
    child.on('error', reject);
    child.on('close', () => {
      try {
        if (!stdout || stdout.length > 16 * 1024 * 1024)
          throw new Error('Native validation returned an oversized or empty response. ' + stderr);
        resolve(stdout);
      } catch (error) {
        reject(error);
      }
    });
  });
  const result = JSON.parse(output) as NativeCliValidation;
  if (typeof result.success !== 'boolean' || !Array.isArray(result.diagnostics))
    throw new Error('Native saved validation returned an invalid CLI result.');
  return {
    ...result,
    diagnostics: result.diagnostics.map((diagnostic) => {
      const location = diagnostic as typeof diagnostic & { sourceUrl?: string };
      // Shaderc reports absolute paths inside the saved Project. These
      // are physical source identities, not JSON pointers or source URLs.
      const physicalRelative = path.isAbsolute(diagnostic.path)
        ? path.relative(projectRoot, diagnostic.path).split(path.sep).join('/')
        : '';
      const physicalSource =
        physicalRelative && !physicalRelative.startsWith('..') && !path.isAbsolute(physicalRelative)
          ? physicalRelative
          : null;
      const source =
        physicalSource ??
        diagnostic.sourcePath ??
        (location.sourceUrl?.startsWith('project:/')
          ? location.sourceUrl.slice('project:/'.length)
          : undefined);
      const relative =
        source && path.isAbsolute(source)
          ? path.relative(projectRoot, source).split(path.sep).join('/')
          : source;
      const sourcePath =
        relative && !relative.startsWith('..') && !path.isAbsolute(relative) ? relative : undefined;
      return {
        ...diagnostic,
        ...(physicalSource ? { path: `/${physicalSource}` } : {}),
        message: diagnostic.message.replaceAll(projectRoot + path.sep, 'project:/'),
        ...(sourcePath ? { sourcePath } : {}),
      };
    }),
  };
}
