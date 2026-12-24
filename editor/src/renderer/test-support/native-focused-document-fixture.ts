import { spawnSync } from 'node:child_process';
import { mkdirSync, mkdtempSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import path from 'node:path';
import {
  authoringProjectSchema,
  type AuthoringProject,
} from '../../shared/project-schema/authoring-project';
import { effectivePreviewLocale } from '../../shared/preview-locale';
import { focusedEditorDocumentRequestEnvelopeSchema } from '../../shared/focused-preview-contracts';

export const nativeFocusedWitness = process.env.NOVELTEA_FOCUSED_PREPARATION_CERTIFY;

/** A deliberately detached normalized fixture for focused host semantics.
 * Actual ProjectSession revision/closure and resource transport are exercised
 * independently by native-focused-preview-preparation.test and CTest. */
export function prepareDetachedFocusedFixture(
  project: AuthoringProject,
  subject: 'stage' | 'composition' | 'room' | 'layout',
  recordId: string,
  inputs: {
    testInputs?: unknown;
    space?: string;
    sampleTimeMs?: number | null;
    roomContext?: { room: string; slot: string };
  } = {},
  sources: Record<string, string | Buffer> = {},
) {
  if (!nativeFocusedWitness) throw new Error('Native focused witness executable is required.');
  const normalized = authoringProjectSchema.parse(project);
  const root = mkdtempSync(path.join(tmpdir(), 'nt-detached-focused-test-'));
  const write = (relative: string, bytes: string | Buffer) => {
    const file = path.resolve(root, relative);
    if (!file.startsWith(root + path.sep)) throw new Error('Invalid fixture source path');
    mkdirSync(path.dirname(file), { recursive: true });
    writeFileSync(file, bytes);
  };
  try {
    for (const asset of Object.values(normalized.assets)) {
      const { data } = asset;
      if (Object.hasOwn(sources, data.source.path)) continue;
      if (data.kind !== 'image')
        throw new Error('Non-image detached fixture requires explicit source bytes.');
      // Valid minimal PNG. The native manifest pins these actual bytes; the
      // authored extent remains an independent semantic witness.
      write(
        data.source.path,
        Buffer.from(
          'iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAwMCAO+aG1sAAAAASUVORK5CYII=',
          'base64',
        ),
      );
    }
    const bootstrap = normalized.scripts[normalized.bootstrapModule.$ref.id]?.data.source.path;
    if (bootstrap === 'scripts/bootstrap.lua' && !Object.hasOwn(sources, bootstrap))
      write(bootstrap, 'return {}\n');
    for (const [relative, bytes] of Object.entries(sources)) write(relative, bytes);
    const result = spawnSync(
      path.resolve(nativeFocusedWitness),
      ['--detached-document-witness', root],
      {
        input: JSON.stringify({
          project: normalized,
          subject,
          recordId,
          locale: effectivePreviewLocale(normalized),
          ...inputs,
        }),
        encoding: 'utf8',
        timeout: 60_000,
        maxBuffer: 16 * 1024 * 1024,
      },
    );
    if (result.status !== 0)
      throw new Error(result.stderr || String(result.error ?? result.status));
    return focusedEditorDocumentRequestEnvelopeSchema.parse(JSON.parse(result.stdout));
  } finally {
    rmSync(root, { recursive: true, force: true });
  }
}
