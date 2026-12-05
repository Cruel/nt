import type { NativeDirtyOwnerPaths } from '../../shared/native-dirty-owner-paths';

export interface ProjectLoadPayload {
  document: unknown;
  nativeSession?: boolean;
  nativeDirtyOwnerPaths?: NativeDirtyOwnerPaths;
  savedDocument?: unknown;
  projectPath: string | null;
  projectFilePath: string | null;
  projectSessionId?: string | null;
  scriptSourcePaths?: Record<string, string>;
}

export interface ProjectSaveMetadata {
  nativeDirtyOwnerPaths?: NativeDirtyOwnerPaths;
  projectPath?: string;
  projectFilePath?: string;
  document?: unknown;
  scriptSourcePaths?: Record<string, string>;
}

export interface ProjectHistoryCursorState {
  cursor: number;
  savedCursor: number;
}
