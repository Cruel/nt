import { spawnSync } from 'node:child_process';
import { it } from 'vite-plus/test';
import {
  authoringProjectSchema,
  type AuthoringProject,
} from '../../shared/project-schema/authoring-project';
import {
  parseCompiledProjectWire,
  type CompiledProjectWire,
} from '../../shared/project-schema/compiled-project';

// These are test-process calls to the real native compiler, not a production
// transport or a substitute compiler. The native CTest registration supplies
// the executable explicitly; independent editor-only tests need no host build.
const executable = process.env.NOVELTEA_COMPILER_CERTIFY;
export const nativeCompilerAvailable = Boolean(executable);
export const nativeIt = it.skipIf(!nativeCompilerAvailable);

export function invokeNativeCompiler<T>(operation: string, value: unknown, args: string[] = []): T {
  if (!executable)
    throw new Error('NOVELTEA_COMPILER_CERTIFY is required for native compiler tests.');
  const result = spawnSync(executable, [operation, ...args], {
    input: JSON.stringify(value),
    encoding: 'utf8',
    maxBuffer: 32 * 1024 * 1024,
    timeout: 60_000,
  });
  if (result.error) throw result.error;
  if (result.status !== 0)
    throw new Error(result.stderr || `Native compiler exited with ${result.status}`);
  return JSON.parse(result.stdout) as T;
}

export function compileNativeFixture(project: AuthoringProject): CompiledProjectWire {
  // Constructed unit fixtures use the editor input schema, not a second
  // semantic compiler. Disk admission is covered by the separate CLI corpus.
  return parseCompiledProjectWire(
    invokeNativeCompiler('--compile-admitted-stdin', authoringProjectSchema.parse(project)),
  );
}

export function nativeSaveContract(
  compiledProject: CompiledProjectWire,
  sourceRevisions?: Readonly<Record<string, string>>,
): string {
  return invokeNativeCompiler('--save-contract-stdin', { compiledProject, sourceRevisions });
}

export function nativeMessageIds(project: AuthoringProject): ReadonlyMap<string, number> {
  return new Map(
    Object.entries(
      invokeNativeCompiler<Record<string, number>>(
        '--message-ids-stdin',
        authoringProjectSchema.parse(project),
      ),
    ),
  );
}
