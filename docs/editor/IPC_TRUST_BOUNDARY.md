# Editor IPC Trust Boundary

## Purpose

Privileged renderer-to-main invocations must not treat possession of the preload API as proof that a
caller is the editor. The main process owns sender authorization, argument admission, and the window
navigation policy.

## Sender authorization

`editor/src/main/editor-ipc-trust-boundary.ts` provides the guarded invoke registrar. Before parsing
arguments or running a handler, it requires all of the following:

- the owning `BrowserWindow` and its `WebContents` are still live;
- the event sender is that exact owning `WebContents`;
- the event sender frame is the owning `WebContents`' current `mainFrame`; and
- the sender frame URL has the exact approved scheme, host, and port.

The packaged origin is `noveltea-editor://app`. Development uses only an HTTP loopback origin derived
from the explicit `NOVELTEA_EDITOR_DEV_SERVER_URL`; it does not admit remote hosts, HTTPS, alternate
ports relative to that configured origin, file URLs, or malformed URLs. A same-origin child frame
and a prior main frame after reload remain untrusted because frame identity is checked independently
of origin.

Authorization failure rejects with the stable `untrusted-sender` boundary code. The preload wrapper
normalizes Electron's serialized main-process error into an `EditorIpcBoundaryError` before it
crosses the context bridge. Renderer callers receive that exact machine-readable code as the error
message rather than Electron's transport-prefixed message; they must not depend on custom Error
properties, which Electron does not preserve across the bridge. Authorization runs before request
parsing and handler execution, and rejection detail must not include request values or local paths.

## Request admission

A guarded registration receives IPC arguments as `unknown[]` and declares one exact parser. A parsing
failure rejects with the stable `invalid-request` code before the service runs. Strict objects reject unknown
keys, tuples reject missing or extra arguments, and every string, list and number has a limit that suits the
capability. The parsers are the `*ArgumentsSchema` exports in
`editor/src/main/editor-ipc-trust-boundary.ts`.

Rules that go beyond bounds:

- **No renderer-selected authority.** Project requests carry `projectSessionId`, never a root or manifest
  path; see [active Project session](project/ACTIVE_PROJECT_SESSION.md). Terminal requests cannot name a shell
  executable or working directory.
- **Windows.** Handlers act on the main-owned editor window, not on one chosen from the event.
- **External links.** Only absolute HTTP(S) URLs reach `shell.openExternal`.
- **Native Project operations.** Patch, Save, reconcile and Test requests also need the admitted worker for
  that session and the expected working revision. A native failure never falls back to another writer.

### Adding a channel

1. Add the name to `editor/src/shared/ipc-channels.ts`.
2. Add a strict, bounded parser to `editor-ipc-trust-boundary.ts`.
3. Register it with `guardedIpc.handle` in `editor/src/main.ts`, passing `<schema>.parse(arguments_)`.
4. Expose it in `editor/src/preload.ts` with `invokeGuarded`, and add its type to
   `editor/src/electron-api.d.ts`.
5. For a `NATIVE_PROJECT_*` channel, name its test in `editor/scripts/certify-native-cli-inventory.mjs`.

Direct `ipcMain.handle(IPC_CHANNELS.*)` registrations are prohibited. `ipc-boundary-inventory.test.ts`
requires one guarded registration for each channel that the preload invokes. The only exceptions are the
retired channels listed in `native-editor-ipc-routing.ts`; do not add to that list.

## Preview server

Project previews and the built-in demonstration share one loopback server but are separate capabilities:

- A Project preview needs an active session. It uses the `127.0.0.1` origin and its own random token. Project
  Asset requests must match both. Changing the root or session, or closing the Project, replaces the token
  and releases prepared files. Reloading a preview does not, because all preview frames share the token.
- The built-in preview accepts only `'viewport-demo'`, with no session or path. It uses the `localhost` origin
  and its own token, and can load only the engine distribution files.

## Editor document navigation

The owning editor window admits only its exact initial editor document:

- packaged: `noveltea-editor://app/index.html`;
- development: the normalized configured development-server URL.

Top-level navigation and top-level server redirects to any other document are prevented, including a
different same-origin path or query and `javascript:`, `data:`, and `file:` targets. Child-frame
redirects remain governed by their owning preview/iframe boundary. Window creation is denied.
Rejected top-level navigation never changes the approved document or origin.

## Privileged renderer trust model

Privileged editor operations share one trust boundary rather than relying on operation-specific
filesystem authority:

- **Renderer sender trust:** main accepts privileged invokes only from the owning live top-level editor
  document at the exact approved origin, with unexpected navigation and redirects prevented.
- **Bounded request contracts and Project authority:** every preload invoke is parsed from `unknown`
  through a strict bounded tuple/object contract. Project-scoped filesystem work derives its root from
  the current opaque `projectSessionId` instead of accepting a renderer-selected root or manifest path.
- **Asset/source access:** original media is authorized by active-session Asset identity, canonical
  containment, regular-file/revision/size checks, and bounded streaming. Embedded-media metadata
  inspection uses that same authority and accepts only Project session plus Asset identity; the
  renderer receives a normalized metadata result rather than a source filesystem path or arbitrary
  file-read capability. ComfyUI edit upload additionally requires an admitted image and a pinned
  loopback HTTP destination with redirects disabled and a 32 MiB upload ceiling.

A renderer invocation can therefore affect Project files only when it comes from the owning top-level
editor document, parses against its declared current contract, presents the current Project session
where required, names an admitted capability, and passes the operation's containment and resource
limits.

## Testing

In `editor/src/renderer/test/`:

- `editor-ipc-trust-boundary.test.ts` tests sender checks, parsers and navigation, and that a rejected
  request never reaches its service.
- `ipc-boundary-inventory.test.ts` compares the preload channels with the main registrations.

The packaged smoke test checks the production origin and the original-Asset protocol over real Electron IPC.
