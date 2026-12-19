# Embedded Terminal

## Current ownership

The embedded Terminal is a globally available bottom-panel surface. The renderer uses xterm.js only as
the terminal emulator/view; Electron main owns the PTY through `TerminalService` and `node-pty`.
Unmounting the Terminal view, collapsing the bottom panel, switching bottom-panel surfaces, or
switching/closing a Project does not terminate or retarget the PTY.

The first PTY is created lazily when the Terminal surface first mounts. Main owns a window-lifetime
multi-session PTY host with a selected session identity and stable monotonic `Terminal N` labels. The
renderer separately owns one window-lifetime xterm emulator per live session. Those emulator instances
continue receiving output while the Terminal panel is hidden or unmounted and their DOM/buffer state is
reattached on remount rather than reconstructed from a truncated text replay. Terminal host/emulator
state is not serialized into Project editor metadata; a Project may still persist `terminal` as its
active bottom-panel identity. Once Terminal has been used, closing the final session immediately creates
a fresh replacement using the current new-terminal creation rules so the host never becomes empty during
that window lifetime.

## Rendering and font fallback

The renderer uses the xterm.js WebGL addon when a terminal session's viewport is attached and the
configured font has loaded. The xterm emulator and PTY remain persistent when a terminal tab or
bottom-panel surface is hidden. Hidden sessions do not allocate WebGL contexts before their first
display; returning to a previously displayed session reuses its renderer. If WebGL initialization
fails or its context is lost, disposing the addon restores xterm.js's DOM renderer without
restarting the shell.

Regular text uses the user's selected terminal font. xterm's custom-glyph drawing handles the
box, block, and other terminal graphics supported by the installed xterm.js version; characters
outside that coverage use Chromium's platform font fallback. NovelTea does not override the user's
font stack with a bundled symbol-only face. The bundled JetBrains Mono font remains the default
for ordinary text, but symbol availability varies with system-installed fonts.

## Creation authority

Terminal creation IPC has no renderer-provided shell or cwd arguments. Main resolves a new session cwd
in this order:

1. the main-owned active Project root, when a Project is open;
2. the editor-wide Terminal fallback cwd stored in user preferences when it exists and resolves to a
   directory; and
3. NovelTea's effective default Project directory (`Documents/NovelTea` by built-in default).

The repair prompt's **Run** action is a separate guarded creation path. A quick native-host probe
offers only detected local Claude Code, Codex or OpenCode executables; without any installed tool,
Run stays disabled and Copy prompt still works. The renderer sends only an active Project session
capability or Project Candidate repair capability, a known harness identifier, authorization flags,
and the user's editable prompt. Main authenticates the capability against its current active Project
or registered candidate root, checks candidate version/consent, invokes the standalone native
`noveltea repair project` preparation, and reauthenticates after preparation before creating a session.
Preparation preserves authored source and custom AGENTS instructions; native diagnostics (including
invalid managed markers) block launch and remain visible in the repair prompt. No renderer-selected
cwd, executable path, shell command, or process arguments become available through IPC.

Repair sessions always launch the **interactive TUI** of the selected tool in the existing
PTY host, with the full initial prompt passed as a single literal argv argument. No headless
repair launch is available: `claude -- <prompt>`, `codex -- <prompt>`, or
`opencode --prompt <prompt>`. OpenCode v2 no longer accepts `--model` in its full-screen TUI,
so an explicit OpenCode model override uses the equally interactive
`opencode mini --model <id> --prompt <prompt>` interface instead. Default starts
the full-screen OpenCode TUI with its configured model. These processes retain
their normal authentication, permissions, provider configuration and sandbox policy;
users can inspect activity, answer prompts, interrupt, and continue the conversation
inside the Terminal. The editor neither synthesizes shell commands from prompt text
nor bypasses tool permission prompts. Windows package manager PowerShell shims
continue to use the fixed encoded argv bridge rather than `cmd.exe`.

Run creates and selects a new independent Terminal session; it never retargets
an existing session. The live PTY receives keyboard input, emits screen updates,
and retains the existing exit/error, Retry, cancellation and close-confirmation
lifecycle. Working directory is not a write sandbox: the user's harness permissions
govern modifications. Normal Project observation/reconciliation handles external
AI edits; there is no separate agent-job or review system.

The Run selector also offers **Default** or a per-harness explicit model override, with optional
manual model ID entry. Default passes no model flag and preserves the harness's configured model.
Chosen harness and model IDs persist in the editor-wide shared user preferences (not Project
source, checkpoint, or browser-local settings). The editor starts an asynchronous, editor-wide
installed-tool and model-catalog preload at startup, before Repair is opened.
The compact Repair dialog uses the shared Select controls in
two aligned rows above its editable Prompt. Every open re-probes installed tools and requests a
fresh catalog in the background, bypassing the native 60-second catalog TTL while retaining the
last usable catalog and selected model until replacement results arrive. A transient failed
refresh does not replace usable cached model choices; actual removals and successfully changed
catalogs update the selectors in place without a loading/reset state.

Host-side catalog discovery is bounded and cached: OpenCode uses its installed `models` command;
Codex uses a short-lived `app-server` `initialize`/`model/list` JSONL exchange;
Claude uses `supportedModels()` only when the optional
local Claude Agent SDK module is already resolvable. NovelTea does not install the SDK, start a
Claude turn, or contact provider APIs itself to populate the picker. When any catalog is unavailable,
Default and manual entry remain available; previously chosen IDs are preserved across availability
changes, and a successful new catalog that omits the saved ID produces a visible warning rather than
substituting another model. The selected model goes directly into the selected tool's ordinary
`--model` argument as a single validated argv value without changing its permissions or sandbox.

Existing sessions keep their original cwd when Project context changes. The Terminal surface presents
session tabs as a vertical rail on the right side of the terminal viewport so session chrome does not
consume terminal height; the rail scrolls independently when many sessions are open. Each session
captures immutable creation metadata: initial cwd, creation time, and the Project's durable id/name when
a Project was the creation context. The opaque active-Project session capability is never stored as terminal origin
metadata. New sessions after a Project switch use the new current Project context, while existing
sessions are never implicitly moved, restarted, renamed, or terminated. On POSIX, main prefers the
user's existing `SHELL` when it resolves to an executable path, then zsh/bash/sh fallbacks. On Windows,
main prefers `pwsh.exe` from `PATH`, then Windows PowerShell. The shell inherits the ordinary editor
process environment with the editor's own CLI directory prepended to PATH. Supported shell
integration restores that precedence after user startup files run, without modifying those files. Repair harness
discovery is a separate bounded check: the main process invokes the selected
Terminal shell with a fixed command to read its effective PATH after normal
startup, falling back to the inherited PATH if unavailable. That PATH is reused
for AI tool identity probing, model catalog subprocesses, and the corresponding
repair PTY launch/relaunch, with the editor CLI directory prepended for the repair PTY.
All ordinary and repair terminals export `NOVELTEA_CLI` as the absolute editor CLI executable
path. The managed Project bootstrap tells agents to use that executable even when a descendant
shell changes PATH. No agent-specific launch overrides or user configuration changes are needed.
No package-manager-specific install directories are embedded.
zsh integration preserves the
normal login/interactive startup chain (`.zshenv`, `.zprofile`, `.zshrc`, and `.zlogin`) through temporary
wrapper files, and PowerShell lifecycle escapes use syntax compatible with both Windows PowerShell 5.1
and modern PowerShell. PowerShell integration wraps the ConsoleHost `PSConsoleHostReadLine` function
that is already responsible for accepting an interactive command; it does not import PSReadLine or
read/write PSReadLine options during Terminal creation. If that function is unavailable, lifecycle
tracking degrades without blocking shell startup. Integrated startup markers and BEL noise are ignored
until the first prompt marker establishes that the shell is ready, so profile or host initialization
cannot create a false running/unread indicator.

## Settings and keyboard behavior

Terminal settings are editor-wide resettable user preferences, not Project state. The current surface
stores a free-form CSS font stack (default `JetBrains Mono, monospace`), bounded 8–32 px font size,
nullable fallback cwd, bounded 100–100,000 line scrollback (default 10,000), and a desktop-notification
toggle that defaults enabled. Font family, font size, and scrollback changes update mounted xterm views
live and refit/resize the PTY; they never restart or retarget a running shell. Typed fallback cwd values
are admitted only after guarded main-process validation confirms an existing directory. Spaces are
allowed. Browse uses the native directory picker, and Reset restores automatic cwd resolution. The
fallback affects only terminals created with no open Project.

`view.toggleTerminal` (default ``Mod+` ``) is the dedicated Terminal shortcut in the central
TanStack Hotkeys registry (`docs/editor/HOTKEYS.md`). It shows Terminal and selects it when another
bottom panel is active or the panel is hidden; invoking it again while Terminal is active hides the
bottom panel. `view.toggleBottomPanel` (default `Mod+J`) and `window.*` commands remain the only
other shortcuts allowed while focus is inside `[data-terminal-panel]`. All other editor shortcuts
(such as `view.commandPalette` or `workbench.closeActiveTab`) are not claimed by the workspace so
shell/TUI bindings reach the PTY. Both toggles can be rebound in Settings → Keyboard Shortcuts,
while xterm selection copy and PTY interrupts remain outside the registry: Windows/Linux `Ctrl+C`
copies only when a selection exists and otherwise reaches the PTY; on macOS `Cmd+C`/`Cmd+V` retain
clipboard semantics while `Ctrl+C` remains the terminal interrupt.

## IPC and lifecycle

The preload exposes narrow guarded operations to ensure the host, create/select/close/relaunch a
session, write terminal data, and resize the PTY. Creation never accepts a renderer-selected shell or
cwd. Session IDs are opaque UUIDs and lifecycle/write/dimension requests are strictly bounded. Main
emits typed output/exit/error events to the renderer. Spawn/native/cwd failures remain represented as
an actionable terminal tab with Retry rather than removing the session.

A shell exit retains its tab, xterm-owned scrollback/emulator state, exit status, and immutable identity.
Relaunch keeps the same session identity and uses its last known cwd when available, otherwise the
immutable initial cwd. Main adds non-destructive shell integration for bash, zsh, and PowerShell without modifying user
startup/profile files. The integration reports semantic command start/completion, optional command exit
status, and live cwd through private terminal control sequences that are removed from visible output.
Preparation is fail-open: unsupported shells or unavailable integration continue as ordinary PTYs with
command state conservatively `unknown`, while BEL handling remains available. Runtime-only metadata
keeps the current command start, latest command timing/status, live cwd, and latest attention event; it
is never persisted as shell history. Exited/error sessions close immediately. The close IPC is
two-phase: an unforced close reports whether confirmation is required, and only an explicitly forced
follow-up terminates a risky PTY.

Terminal attention is renderer-window state rather than Project state. A semantic command completion
that occurs while its terminal is unseen becomes unread only when the command ran for at least three
seconds; BEL marks an unseen terminal unread independently of command lifecycle. Events on the exact
selected, visible terminal do not create unread state. Terminal tabs show running activity separately
from unread attention, with unread taking precedence, and the outer Terminal bottom-panel entry shows
one aggregate unread dot while any session remains unread. Reopening Terminal onto an already-selected
unread session waits about three seconds before beginning its fade; hiding Terminal before that delay
cancels passive acknowledgment. Directly selecting an unread terminal, or switching away from an unread
selected terminal, begins its fade immediately. Repeated events update the latest attention metadata
without multiplying unread state.

Native desktop notification projection is optional and privacy-safe. Renderer attention state requests
at most one notification for each unread period and only while the Terminal desktop-notification
preference is enabled. The guarded request carries only the opaque terminal session id plus the semantic
attention kind; renderer-provided titles, bodies, commands, cwd values, prompts, or output are never
accepted. Electron main independently suppresses requests while NovelTea is focused or when native
notifications are unsupported, resolves the stable `Terminal N` label from its own terminal host, and
generates generic notification text from the editor localization resources for the effective editor
language. Notification construction/show failures are fail-silent and never
affect PTY behavior. Clicking a notification restores/shows/focuses NovelTea, sends a typed session-id
click event to the renderer, opens Terminal, selects the originating session, and immediately begins its
unread acknowledgment fade. macOS signing/notification availability therefore cannot gate terminal
functionality.

Application/window close uses the existing renderer close handshake. Main reports one aggregate count
of running/unknown terminal sessions; the renderer asks for one confirmation before metadata cleanup
and confirmed shutdown. Completing the handshake explicitly terminates known descendants/process groups
best-effort before closing each window-owned PTY, rather than relying on the PTY shell PID alone. Windows shutdown/logoff (`query-session-end`) and macOS/Linux system
shutdown (`powerMonitor`'s `shutdown` event) bypass the interactive terminal confirmation, do not call
`preventDefault()`, and perform immediate best-effort PTY cleanup rather than blocking the operating
system.

## Distribution

`node-pty` 1.1.0 is an explicitly admitted MIT-licensed native production dependency. Its production
package closure includes `node-addon-api` 7.1.1 and platform-native node-pty objects; Vite preserves
`node-pty` as an external runtime package, pnpm's native-build allowlist admits its install step,
production staging verifies the exact dependency and loads its native module, and electron-builder
unpacks the `node-pty` tree from ASAR. Foreign platform/architecture prebuild tuples are pruned before
staging and rejected by stage/package verification; the permanent packaged-app smoke exercises PTY
spawn, I/O, resize, normal exit, and explicit termination on Linux x64, Windows x64, and macOS arm64
release runners. This Electron-main native module stays outside NovelTea's engine/player C++ target
graph; the boundary is documented in `docs/architecture/CXX_RUNTIME_DEPENDENCY_POLICY.md`.
