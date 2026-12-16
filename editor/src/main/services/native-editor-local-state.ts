import { constants } from 'node:fs';
import { lstat, open, readFile, realpath } from 'node:fs/promises';
import path from 'node:path';
import { z } from 'zod';
import type { AuthoringProject } from '../../shared/project-schema/authoring-project';
import {
  EDITOR_PROJECT_STATE_SCHEMA,
  editorProjectStateSchema,
  emptyEditorProjectState,
  lastSuccessfulPlatformExportIdentitySchema,
  type EditorProjectState,
} from '../../shared/project-schema/editor-project-state';
import { EDITOR_LOCAL_STATE_SCHEMA } from '../../shared/project-workspace/project-workspace-contracts';
import {
  nativeEditorLocalState,
  projectWorkspaceLocalStateFile,
} from '../../shared/editor-local-state-file';
import { quarantineRecoveryFile, readBoundedRecoveryFile } from './native-dirty-checkpoint-store';
import type { NativeDirtyCheckpoint } from './native-authoring-working-project';

// Only non-Project UI state is decoded here. Tracked editor organization comes
// from native editor.yaml admission, never from this optional local document.
const localStateSchema = editorProjectStateSchema
  .omit({ schema: true, chapters: true, tags: true, recordMetadata: true })
  .extend({ schema: z.literal(EDITOR_LOCAL_STATE_SCHEMA) })
  .strict();
const LOCAL_STATE_MAX_BYTES = 24 * 1024 * 1024;

/** Local UI recovery never overrides native Project content. Preserve
 * incompatible or orphaned recovery before replacing the active document. */
export async function readNativeEditorLocalState(
  projectRoot: string,
  nativeProject: AuthoringProject,
  onRecoveryWarning: (message: string) => void = () => {},
  nativeTextSources: NativeDirtyCheckpoint['textSources'] = {},
): Promise<EditorProjectState> {
  const root = await realpath(projectRoot);
  const directory = path.join(root, '.noveltea', 'editor');
  const filename = path.join(directory, 'state.json');
  let local = emptyEditorProjectState();
  let source: Awaited<ReturnType<typeof lstat>> | undefined;
  let invalid = false;
  try {
    for (const component of [path.join(root, '.noveltea'), directory, filename]) {
      const stat = await lstat(component);
      if (stat.isSymbolicLink()) throw new Error('Editor recovery path is a symbolic link.');
      if (component === filename && !stat.isFile())
        throw new Error('Editor recovery document is not a regular file.');
      if (component !== filename && !stat.isDirectory())
        throw new Error('Editor recovery directory is not a directory.');
      if (component === filename) source = stat;
    }
    const handle = await open(filename, constants.O_RDONLY | (constants.O_NOFOLLOW ?? 0));
    let bytes: Buffer | undefined;
    try {
      const stats = await handle.stat();
      if (!stats.isFile() || stats.ino !== source?.ino || stats.dev !== source?.dev)
        throw new Error('Editor recovery document changed during inspection.');
      if (stats.size <= LOCAL_STATE_MAX_BYTES)
        bytes = await readBoundedRecoveryFile(handle, LOCAL_STATE_MAX_BYTES);
    } finally {
      await handle.close();
    }
    invalid = true;
    if (bytes && bytes.byteLength <= LOCAL_STATE_MAX_BYTES) {
      try {
        const parsed = localStateSchema.safeParse(
          JSON.parse(new TextDecoder('utf-8', { fatal: true }).decode(bytes)) as unknown,
        );
        if (parsed.success) {
          local = { ...local, ...parsed.data, schema: EDITOR_PROJECT_STATE_SCHEMA };
          invalid = false;
        }
      } catch {
        // Invalid JSON/UTF-8 is preserved as opaque recovery evidence.
      }
    }
  } catch (error) {
    if ((error as NodeJS.ErrnoException).code !== 'ENOENT') {
      throw new Error(
        `Editor local state cannot be recovered: ${error instanceof Error ? error.message : String(error)}. The original recovery was preserved.`,
      );
    }
  }
  if (source && invalid) {
    const archive = await quarantineRecoveryFile(filename, directory, source);
    onRecoveryWarning(
      `Editor local recovery could not be read. The saved Project is available, and the original recovery is preserved at ${archive}.`,
    );
  } else if (source) {
    const hasContentCopy = Object.values(local.recovery.saveUnitsById).some(
      (entry) => entry.patches.length > 0 || entry.externalConflict,
    );
    const staleText = Object.entries(local.sourceRecoveryById).filter(([, entry]) => {
      if (!Object.hasOwn(nativeTextSources, entry.file.projectRelativePath)) return false;
      const native = nativeTextSources[entry.file.projectRelativePath];
      return native && native.text !== entry.text;
    });
    if (hasContentCopy || staleText.length) {
      // Preserve the old inode before atomically replacing local metadata;
      // interruption before replacement leaves the original active.
      local = nativeEditorLocalState(local);
      local.sourceRecoveryById = { ...local.sourceRecoveryById };
      for (const [id, entry] of staleText)
        local.sourceRecoveryById[id] = {
          ...entry,
          text: nativeTextSources[entry.file.projectRelativePath]!.text,
        };
      const archive = await quarantineRecoveryFile(
        filename,
        directory,
        source,
        projectWorkspaceLocalStateFile(local),
      );
      onRecoveryWarning(
        `A separate editor recovery copy could not be treated as authoritative Project content. Native recovery remains authoritative. The original unsaved recovery is preserved at ${archive}.`,
      );
    }
  }
  // The native CLI publishes this separate ignored record rather than
  // replacing state.json, which the live editor writes independently. Overlay
  // only an identity newer than the editor's own successful export metadata.
  const identityFile = path.join(directory, 'platform-export-identity.json');
  try {
    const metadata = await lstat(identityFile);
    if (!metadata.isFile() || metadata.isSymbolicLink() || metadata.size > 4096)
      throw new Error('Platform export identity record is not an ordinary file.');
    const document = z
      .object({
        format: z.literal('noveltea.platform-export-identity'),
        applicationId: z.string(),
        saveNamespace: z.string(),
        completedAt: z.string(),
      })
      .strict()
      .parse(JSON.parse(await readFile(identityFile, 'utf8')) as unknown);
    const identity = lastSuccessfulPlatformExportIdentitySchema.parse({
      applicationId: document.applicationId,
      saveNamespace: document.saveNamespace,
      completedAt: document.completedAt,
    });
    if (
      !local.lastSuccessfulPlatformExportIdentity ||
      Date.parse(document.completedAt) >=
        (Date.parse(local.lastSuccessfulPlatformExportIdentity.completedAt ?? '') || 0)
    )
      local = { ...local, lastSuccessfulPlatformExportIdentity: identity };
  } catch (error) {
    if ((error as NodeJS.ErrnoException).code !== 'ENOENT')
      throw new Error(
        `Platform export identity cannot be recovered: ${error instanceof Error ? error.message : String(error)}`,
      );
  }
  return {
    ...local,
    chapters: nativeProject.editor.chapters,
    tags: nativeProject.editor.tags,
    recordMetadata: nativeProject.editor.recordMetadata,
  };
}
