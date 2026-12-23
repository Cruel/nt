# Embedded Terminal

The Terminal bottom panel, and how **Fix** and **Explain** start an AI tool in it.

## Ownership

| Part | File |
| --- | --- |
| Shell processes and sessions, in Electron main | `editor/src/main/services/terminal-service.ts` |
| Command tracking for bash, zsh and PowerShell | `editor/src/main/services/terminal-shell-integration.ts` |
| Desktop notifications | `editor/src/main/services/terminal-notification-service.ts` |
| One xterm view per session | `editor/src/renderer/workbench/terminal-window-host.ts` |
| The panel and its session tabs | `editor/src/renderer/workbench/TerminalPanel.tsx` |
| Unread state | `editor/src/renderer/workbench/terminal-attention-store.ts` |
| Shared types and preferences | `editor/src/shared/terminal.ts`, `terminal-preferences.ts` |
| Finding and starting AI tools | `repair-harness-service.ts`, `repair-model-catalog-service.ts` in `editor/src/main/services/` |

Main owns the processes and the renderer owns the display. Both last as long as the window:

- Hiding the panel, changing panel, or switching or closing a Project never stops a shell, restarts it or moves
  it to another folder.
- Hidden xterm views keep receiving output, so they are reattached, not rebuilt.
- The first shell starts when the panel first opens. Closing the last session starts a new one.
- Terminal state is never saved in a Project, apart from `terminal` being its selected panel.
- A session remembers the ID and name of the Project it started in, never the active Project session ID.

xterm draws with WebGL when it can and falls back to its DOM renderer without restarting the shell.

## Creating a session

The renderer cannot choose the shell or the folder. Main uses the first of these that exists:

1. the open Project's folder
2. the fallback folder in Terminal settings
3. the default Project folder

A session keeps the folder it started in. The shell is the user's `SHELL`, then zsh, bash or sh. On Windows it is
`pwsh.exe`, then Windows PowerShell.

Every session gets the editor's CLI folder at the front of `PATH`, and `NOVELTEA_CLI` with the full path of the
CLI. Shell integration puts that folder first again after the user's startup files have run, without changing
those files. It also reports when a command starts and ends, and the current folder. If it cannot be set up, the
shell still works and its command state is `unknown`.

## Exit, errors and closing

- An exited session keeps its tab, output and status. Relaunching reuses the session in its last known folder.
- A shell that fails to start stays as a tab with **Retry**.
- Closing a session that is running, or whose state is unknown, needs confirmation. The first close request only
  reports this, and the second must be forced.
- Closing the window asks once for all sessions, then ends each shell and its child processes.
- When the system shuts down, main ends the shells at once and does not ask.

## Unread state and notifications

A hidden session becomes unread when a command that ran for at least three seconds finishes, or when it rings the
bell. Selecting the session clears the mark. Reopening the panel on an unread session clears it after a short
delay.

Desktop notifications are optional and appear only while the editor is not focused. The renderer sends only the
session ID and the reason. Main writes the text, so commands, output and folders never appear in a notification.

## Settings and keys

Terminal settings are editor preferences: font, size, line height, scrollback, fallback folder and notifications.
Changes apply to open terminals without restarting them. Main checks that a fallback folder exists before saving
it.

While the Terminal has focus, only the bottom panel, Terminal and `window.*` shortcuts reach the editor. All
others go to the shell. On Windows and Linux, `Ctrl+C` copies only when text is selected. See
[Hotkeys](HOTKEYS.md).

## Starting an AI tool

**Run** in the repair prompt starts Claude Code, Codex or OpenCode in a new session, if it is installed.

- The renderer sends only the Project session or repair candidate, the tool's name, a model ID, consent flags and
  the prompt. It never sends a path, command or arguments.
- For **Fix**, main first runs `noveltea repair project`, and checks the Project again before starting. A failure
  there stops the launch and shows in the prompt.
- Always start the tool's interactive interface and pass the prompt as one argument, never through a shell
  command. The user keeps the tool's own permissions, sandbox and login.
- The tool runs in the Project folder but is not confined to it. Its edits arrive like any other
  [external change](project/PROJECT_EXTERNAL_CHANGES_AND_CONFLICTS.md).
- Tools are found with the `PATH` from the user's shell. Do not add install folders for particular package
  managers.
- **Default** passes no model. If a saved model is missing from the tool's list, show a warning and do not
  replace it. If the list cannot be loaded, Default and typing a model still work.
- Reading the model list must not start a conversation or call a provider directly.

## Packaging

`node-pty` is a native dependency of Electron main only. Vite keeps it external, and staging and packaging check
its platform files. See [Build and distribution](BUILD_AND_DISTRIBUTION.md).

## Testing

`terminal-service.test.ts`, `terminal-panel.test.tsx`, `terminal-notification-service.test.ts`,
`repair-harness-service.test.ts` and `repair-prompt-dialog.test.tsx` in `editor/src/renderer/test/`.
