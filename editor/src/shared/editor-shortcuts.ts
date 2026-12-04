export type EditorShortcutCommand =
  | 'new'
  | 'open-project'
  | 'save'
  | 'save-as'
  | 'close-active-tab'
  | 'reopen-closed-tab'
  | 'command-palette'
  | 'toggle-bottom-panel'
  | 'toggle-terminal'
  | 'toggle-sidebar'
  | 'undo'
  | 'redo'
  | 'stage-select'
  | 'stage-move'
  | 'stage-rotate'
  | 'stage-scale'
  | 'stage-orientation'
  | 'stage-pivot'
  | 'stage-frame'
  | 'stage-cancel';

export interface EditorShortcutInput {
  type: string;
  key: string;
  control: boolean;
  meta: boolean;
  alt: boolean;
  shift: boolean;
  isComposing?: boolean;
}

export function resolveEditorShortcutCommand(
  input: EditorShortcutInput,
  stageEdit = false,
): EditorShortcutCommand | null {
  if (input.type !== 'keyDown' || input.alt || input.isComposing) {
    return null;
  }
  if (!(input.control || input.meta)) {
    if (!stageEdit || input.shift) return null;
    switch (input.key.toLowerCase()) {
      case 'q':
        return 'stage-select';
      case 'w':
        return 'stage-move';
      case 'e':
        return 'stage-rotate';
      case 'r':
        return 'stage-scale';
      case 't':
        return 'stage-orientation';
      case 'v':
        return 'stage-pivot';
      case 'f':
        return 'stage-frame';
      case 'escape':
        return 'stage-cancel';
      default:
        return null;
    }
  }

  switch (input.key.toLowerCase()) {
    case 'z':
      return stageEdit ? (input.shift ? 'redo' : 'undo') : null;
    case 'y':
      return stageEdit && !input.shift ? 'redo' : null;
    case 'n':
      return 'new';
    case 'o':
      return input.shift ? null : 'open-project';
    case 's':
      return input.shift ? 'save-as' : 'save';
    case 'w':
      return 'close-active-tab';
    case 't':
      return input.shift ? 'reopen-closed-tab' : null;
    case 'p':
      return 'command-palette';
    case 'j':
      return 'toggle-bottom-panel';
    case '`':
      return 'toggle-terminal';
    case 'b':
      return 'toggle-sidebar';
    default:
      return null;
  }
}

/** The main process must classify the actual focused frame before consuming
 * keyboard input. Never infer Edit from the selected workbench tab. */
export function classifyPreviewShortcutFrame(
  frameUrl: string,
  session: { origin: string; sessionToken: string } | null,
): 'unrelated' | 'interactive' | 'stage-edit' {
  if (!session) return 'unrelated';
  try {
    const url = new URL(frameUrl);
    if (
      url.origin !== session.origin ||
      url.pathname !== '/' ||
      url.searchParams.get('sessionToken') !== session.sessionToken
    )
      return 'unrelated';
    return url.searchParams.get('stageViewport') === 'edit' ? 'stage-edit' : 'interactive';
  } catch {
    return 'unrelated';
  }
}
