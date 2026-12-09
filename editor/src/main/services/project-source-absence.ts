import { lstat } from 'node:fs/promises';
import path from 'node:path';
import { isSafeProjectAssetPath } from '../../shared/project-schema/authoring-assets';

/** Prove a missing relative source without following a symlink or treating a
 * permission/read failure as absence. The caller supplies a canonical root. */
export async function proveProjectSourceAbsent(root: string, relative: string): Promise<boolean> {
  if (!isSafeProjectAssetPath(relative) || relative.includes('\0')) return false;
  let candidate = root;
  for (const part of relative.split('/')) {
    candidate = path.join(candidate, part);
    try {
      if ((await lstat(candidate)).isSymbolicLink()) return false;
    } catch (error) {
      return (error as NodeJS.ErrnoException).code === 'ENOENT';
    }
  }
  return false;
}
