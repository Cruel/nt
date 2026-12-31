# Editor Build and Distribution

## Authoritative Workspace

The repository root owns the JavaScript workspace, pnpm lockfile, Node version, and stable editor
commands. Install from the root with the exact toolchain pinned by `.node-version`, `package.json`,
and `pnpm-workspace.yaml`:

```sh
corepack enable
pnpm install --frozen-lockfile
```

Do not create an editor-local workspace or lockfile. The editor package remains
`noveltea-editor` under the root workspace.

## Product Version and Release Identity

The repository-root `VERSION` file is the sole authored NovelTea product version. It uses
`MAJOR.MINOR.PATCH[-prerelease]`. Do not duplicate the product version in `editor/package.json`,
`vcpkg.json`, CMake source, CLI source, tests, or release-workflow inputs.

CMake reads `VERSION` before `project()`: `NOVELTEA_VERSION` retains the complete product version,
while the numeric `MAJOR.MINOR.PATCH` core is supplied to CMake's `project(VERSION ...)` field. Vite+
uses the same shared parser as release tooling and injects the value into editor bundles; the
native C++ standalone CLI embeds its pinned build identity during the CMake build. Release staging
writes the canonical product version into packaged application metadata. Non-release staging,
including ordinary local and CI builds, uses a derived development build identity instead: `1.0.0`
becomes `1.0.0-dev.<revision>`, and an existing prerelease such as `1.1.0-rc.1` becomes
`1.1.0-rc.1.dev.<revision>`. These development versions are derived from `VERSION`; they are not
independently authored product versions. Editor
runtime product-version reporting and release-matched template downloads use the injected canonical
product version rather than Electron's staged package version.

A manual `Release` workflow run uses GitHub's built-in **Use workflow from** selection as the source
revision and derives `v<VERSION>` automatically. It qualifies the complete release inventory from an
existing `master` Build, without compiling or publishing. See
[Release candidates](../build/RELEASE_CANDIDATES.md#how-release-decides). A pushed `v*` tag is authoritative external release
identity: `.github/validate-release-version.mjs` requires the pushed tag to equal `v<VERSION>` before
release work proceeds, and only a successful tag-triggered run reaches publication.

## Stable Commands

Run these from the `editor/` directory:

```sh
pnpm dev
pnpm dev:skip-preview
pnpm check
pnpm test
pnpm build
pnpm stage
pnpm package
pnpm artifact
pnpm package:smoke
```

`dev` builds the profiler-enabled `web-editor-preview` engine preview before starting the editor.
`dev:skip-preview` requires that preview to already exist. From the root, prefix with `pnpm -C editor run`.

For local Linux/macOS development, prefer `./scripts/run-editor.sh` (or
`./scripts/run-editor.sh --skip-preview`). The wrapper incrementally builds the native
Node-API Project authoring addon and exports `NOVELTEA_AUTHORING_NODE_ADDON` before starting
the editor. An explicitly supplied addon path bypasses this build but must point to an existing
file. Direct `pnpm dev` launches still require the addon environment variable to be configured
separately. The addon is distinct from the standalone `noveltea` CLI.

## Vite+ Toolchain

Build-only tools, such as the compiled-Project golden generator, go to `editor/dist-build-tools` and are
never staged. The shipped `noveltea` CLI is a C++ executable; see [CLI](CLI.md). The editor's main process,
preload, renderer and schema generation use TypeScript.

Vite+ owns renderer development/build, Vitest, Oxlint, Oxfmt, the cacheable task graph, and the
main/preload/Node-tool executable bundles. `tsc --noEmit` remains an explicit independent check.

The Vite+, Vite core alias, and Vitest versions are one coordinated tuple in the root workspace
catalog. To upgrade it:

1. Run the current official Vite+ migration against the editor.
2. Update all three exact catalog versions together.
3. Regenerate only the root lockfile.
4. Run `pnpm -C editor run check`, `pnpm -C editor run test`, `pnpm -C editor run build`, compiler parity, staging, package
   verification, and package smoke before accepting the tuple.

Do not add a second version registry or an Electron/Vite integration framework.

## Development Coordinator

`editor/scripts/dev-editor.mjs` is the sole owner of Electron development processes. It selects a
stable loopback renderer origin at `http://localhost:5174`, starts the Vite+ renderer and pack
watchers through the active pnpm entrypoint (with the platform-specific pnpm launcher as a fallback;
on Windows the `.cmd` fallback runs through the system command interpreter), waits for
renderer/main/preload and engine-preview
readiness, then launches the workspace Electron executable with `NOVELTEA_EDITOR_DEV_SERVER_URL`.
The release workflow's Linux-only coordinator smoke may set `NOVELTEA_EDITOR_DEV_NO_SANDBOX=1` so the
GitHub-hosted runner can launch the development Electron binary without a configured SUID sandbox;
normal development and packaged launches do not set this escape hatch.

The stable hostname and port are part of the editor settings contract because Chromium local
storage is origin-scoped. `NOVELTEA_EDITOR_DEV_PORT` and `--port` remain available for isolated
smokes, but changing the port intentionally selects a separate development storage origin.

Renderer changes use Vite HMR without restarting Electron. Successful main or preload rebuilds
trigger one debounced, serialized Electron restart. Failed initial builds and failed rebuilds are
surfaced rather than treated as successful output. After a failed pack rebuild, the coordinator keeps
the current Electron process alive, replaces the failed pack watcher after the next relevant source
or configuration change, and restarts Electron only after corrected output is written. Ctrl-C,
termination signals, child failure, and parent exit terminate the complete process tree on Linux,
macOS, and Windows.

Development and packaged launches share the explicit application-data namespace
`noveltea-editor`. On Linux this resolves under `~/.config/noveltea-editor`; equivalent platform
application-data roots are used on Windows and macOS. The generic Electron application-data
directory is not used.

## Production Stage

`pnpm -C editor run stage` builds a fresh application under `editor/out/electron-builder/stages/`. The
published stage is created transactionally from a temporary directory and verified again after
relocation.

```text
stage/
  app/
    package.json
    dist-electron/
    node_modules/
  resources/
    engine-preview/
    editor-assets/
    authoring/noveltea-authoring-node.node
    bin/
    tools/ffmpeg/
  stage-manifest.json
```

`stage-manifest.json` uses the exact `noveltea.editor-stage-manifest` identity and version 1. Package
verification rejects a missing or unsupported identity/version instead of treating an older stage as
current.

The native Project authoring addon is a **production editor host-only** Node-API module. Before
staging, build it with `node editor/scripts/build-native-authoring-addon.mjs --addon-only`, then set
`NOVELTEA_AUTHORING_NODE_ADDON` to `build/native-authoring-host/noveltea-authoring-node.node`.
The builder obtains checksum-checked headers and (on Windows) the import library matching the exact
lockfile Electron version through pinned node-gyp, and compiles pinned host-only libfyaml/jsoncons
plus the libunibreak and fast_float used by the engine text sources it shares.
Staging requires the addon, copies its exact bytes into the separate `resources/authoring` closure,
and verifies its contents and resource hash on relocation. electron-builder includes that closure
outside ASAR so the production editor worker can load it by absolute resource path. Without the addon,
Projects cannot be opened; there is no TypeScript fallback.

The `native-authoring-hosts` CI matrix builds and certifies the addon and real Project sessions on
Linux x64, Windows x64, and macOS arm64. It runs the existing watcher, reconciliation, conflict,
transaction, and revision tests against the host module, and launches the bundled worker under
Electron's actual Node runtime to catch ABI/load failures. Build's editor jobs compile the matching
native addon on the packaging host and require it in the produced application. For Linux releases,
the source is compiled inside the pinned manylinux 2.28 compatibility image and dynamically
links libstdc++, avoiding a duplicate static C++ runtime inside Electron's process. CI checks this
linkage explicitly and audits the editor's glibc 2.36 / GLIBCXX 3.4.30 ceilings. This avoids raising
the editor binary's compatibility floor to the Ubuntu runner's libc. macOS addons explicitly target
macOS 14 and their Mach-O minimum is audited on the release runner. Players and exported packages
never link or receive the authoring library.

The application closure comes from the root lockfile through
`pnpm -C editor --prod deploy`. The admitted top-level production dependencies are the exact `sharp`
and `node-pty` versions. Sharp's platform-specific `@img` packages/libvips closure and node-pty's
native support packages are transitive. The deployed metadata contains no workspace/catalog
protocols, scripts, development dependencies, or source paths.

The stage manifest records application identity, release tag/version, source revision, target
platform/architecture, Electron and embedded Node versions, installed production packages, every
staged file hash/mode/size, aggregate resource hashes, and relocation validation. Stage verification
also executes a real `sharp` encode/decode operation, loads the staged `node-pty` native module, and
rejects undeclared files, source trees, tests, caches, type-only packages, private keys, and
checkout-path leaks. node-pty staging prunes prebuild directories for other platform/architecture
tuples before the manifest is created, and both stage and packaged verification require the exact
current node-pty version plus the target-appropriate native binding rather than accepting an arbitrary
`.node` file from another desktop target. macOS staging normalizes the required `spawn-helper`
execute bit, and electron-builder's post-pack hook reasserts it after ASAR unpacking before DMG/ZIP
creation. Verification rejects a missing or non-executable helper.

The standalone `noveltea` CLI must be built for the release-admitted host or supplied by
`NOVELTEA_CLI_PATH`. Normal staging refreshes the repository CLI automatically and copies it to
`resources/bin/noveltea`; that directory contains no `noveltea-editor-tool` compatibility frontend
and no sibling bgfx `shaderc` executable. The CLI stages its five review movement VRMA clips
(`head-turn-stop.vrma`, `body-turn-stop.vrma`, `Idle_Talking_Loop.vrma`, `Walk_Loop.vrma`,
`Sprint_Loop.vrma`) and their CC0 notice (`NOTICE.txt`) under
`resources/bin/assets/review-motions/`, sourced from `tools/editor_tool/review-motions/`. Those
files are CLI-only authoring assets; players and exported game packages do not receive them.
`scripts/generate-review-motions.py` regenerates the two turn-and-stop clips deterministically,
and `--check` verifies both generated clips and the pinned third-party SHA-256 digests in
`tests/assets/models.lock.json`. Linux builds use the native host toolchain. Windows CLI
builds use the dedicated MinGW GNU native-tooling/vcpkg closure; the ordinary Windows desktop
player/editor remains an independent
MSVC build. CLI certification rejects MinGW runtime DLL dependencies so the published executable
remains relocatable. Shader compilation and raw shaderc forwarding use the statically linked native
tooling inside `noveltea`. Packaged native operations resolve the installation-relative CLI and do
not depend on `PATH`. The profiler-enabled engine preview must exist at
`build/web-editor-preview/apps/editor_preview`; `pnpm -C editor run engine:preview:build` produces it.

Linux DEB and RPM packages install their application closure under `/opt/noveltea-editor` and expose
both public commands through the ordinary system command path:

```text
/usr/bin/noveltea-editor -> /opt/noveltea-editor/noveltea-editor
/usr/bin/noveltea        -> /opt/noveltea-editor/resources/bin/noveltea
```

The editor continues to invoke its installation-relative CLI so its native operations cannot select
an unrelated `noveltea` from `PATH`. The public link exposes that same bundled, certified binary to
terminal users. Package removal unregisters only these package-owned alternatives. AppImage remains
portable and does not mutate `/usr/bin`; users choose its location or use desktop/AppImage integration.

The Windows NSIS installer exposes its bundled `resources\\bin\\noveltea.exe` through the selected
installation scope's `PATH`. Per-user installs update the user environment; per-machine installs
update the machine environment. The installer records the exact entry it owns, broadcasts the
environment change, and removes only that entry on uninstall. If another `noveltea.exe` is already
available, interactive installation preserves it by default and offers an explicit choice to prefer
the editor CLI; silent installation preserves the existing command.

## Packaging and Security

`pnpm -C editor run package` creates and verifies an unpacked host application. `pnpm -C editor run artifact`
creates native host distributables. electron-builder receives only the staged application and
separate staged resources.

Production staging prunes JavaScript source maps from the deployed application closure and package
verification rejects remaining `.map` files, raw first-party `.ts`/`.tsx`, embedded TypeScript source,
or source-checkout path leakage. Development Electron/Vite outputs may retain source maps; they are
not public release contents.

Application identity is defined in authoritative metadata rather than main-process constants:

- `editor/package.json` owns the internal package name, human-facing `productName`, and Linux
  `desktopName`;
- `editor/electron-builder.config.mjs` owns the reverse-domain application ID, executable name,
  artifact naming, and native target settings;
- `editor/branding/icon.svg` is the scalable master icon for Linux and macOS.
  Windows consumes the checked-in multi-resolution `branding/windows/icon.ico`
  directly, avoiding electron-builder's Windows SVG converter shutdown crash.
  Regenerate the ICO after changing the SVG with
  `node editor/scripts/generate-windows-icon.mjs` (installed editor dependencies required);
- `editor/src/main.ts` only overrides the runtime user-data directory to the stable lowercase
  `noveltea-editor` namespace.

Linux packaging enables `syncDesktopName` so the installed desktop entry, Electron application ID,
window class, launcher highlighting, and dock/taskbar grouping share the same identity.

Native desktop metadata also registers `.ntproject` as the **NovelTea Project** editable-source file
type and registers the `noveltea` custom URL scheme. Electron startup owns one application instance:
macOS `open-file` / `open-url`, initial command-line arguments, and subsequent-instance command lines
are normalized through the same desktop Project-import handoff queue. The custom protocol is therefore
`noveltea://`; the editor does not register a second website-handoff scheme. Signing and notarization
remain separate release inputs and are not required for this registration to be present in unsigned
local/CI packages.

The application is ASAR-only. The complete `node_modules/sharp`, `node_modules/@img`, and
`node_modules/node-pty` trees are explicitly unpacked. Engine preview, editor assets, and native tools
are outside ASAR under `process.resourcesPath`. Package verification inspects ASAR contents, the
Sharp binding/libvips closure, the node-pty native binding, metadata, resources, executable identity,
and Electron fuses.

Required fuse values are:

```text
RunAsNode=false
EnableCookieEncryption=true
EnableNodeOptionsEnvironmentVariable=false
EnableNodeCliInspectArguments=false
EnableEmbeddedAsarIntegrityValidation=true
OnlyLoadAppFromAsar=true
LoadBrowserProcessSpecificV8Snapshot=false
GrantFileProtocolExtraPrivileges=false
WasmTrapHandlers=true
```

`pnpm -C editor run package:smoke` launches the latest unpacked application under a temporary profile. On
Linux it uses Xvfb. The smoke verifies main startup, renderer load, preload API, packaged custom
protocol and traversal rejection, isolation headers, engine-preview serving, editor assets, native
tool presence, a real packaged `sharp` operation, and a real packaged node-pty lifecycle: spawn the
supported local shell, exchange input/output, resize columns/rows, observe a known shell exit status,
and explicitly terminate a second PTY cleanly. Release CI runs the same artifact/package-smoke path on
Linux x64, Windows x64, and macOS arm64; the macOS host CLI is built on the already-qualified Apple
Silicon desktop-host runner and then consumed by the editor packaging job. Package smoke never resolves
node-pty or the CLI from a developer checkout or global installation.

## Native Artifacts and Release Collection

Artifacts are native-host only:

| Host | Target architecture | Artifacts |
| --- | --- | --- |
| Linux | x64 | AppImage, DEB, RPM |
| Windows | x64 | NSIS installer |
| macOS | arm64 | DMG, ZIP |

Linux packaging requires the ordinary Electron desktop libraries plus `rpm` and `fakeroot`.
Windows NSIS validation must run on Windows, and DMG/ZIP validation must run on Apple Silicon macOS.
CI owns the targets unavailable on the current development host. Desktop release certification keeps
player and authoring ABI contracts separate. The export and launch checks on all three hosts use the
standalone `noveltea` CLI built under the authoring compatibility contract. It is never linked into a
player template. Native-player smoke
tests may set `NOVELTEA_PLAYER_HEADLESS_ERRORS=1` so startup failures are reported on stderr instead
of blocking CI behind a modal error dialog; shipped players retain the normal dialog behavior when
that variable is absent.

Tagged and manually qualified releases require Linux x64 and Windows x64 editor artifacts. Linux
authoring binaries are built in a digest-pinned Debian 12 container (glibc 2.36) and audited before
the exact CLI bytes are published and embedded in the editor. The macOS editor and host CLI target
macOS 14 even though exported macOS players target macOS 11. Linux players are built separately in a
digest-pinned glibc 2.28 environment and statically link the GNU C++ runtime, so neither the native CLI nor
the editor build host can raise the game-runtime floor. Windows players target Windows 10 1809 while
Windows authoring follows the MinGW native authoring host contract. Release aggregation
rejects a missing or unexpected CLI, editor, or player-template platform artifact before a GitHub
Release can be created.

Pinned private FFmpeg authoring tools are staged separately under `resources/tools/ffmpeg`, never in
the PATH-exposed `resources/bin` directory. Host CLI builds download and checksum-verify the complete
`nt-tools` release pin, validate its source/license closure, then retain only the executable, licenses,
provenance, and source-location notice in the NovelTea installation. Editor stage/package checks and
smoke validate that trimmed bundle. See [Media Tools](MEDIA_TOOLS.md) for the shared service, explicit
developer/distro override, and offline archive input.

The editor does not bundle player templates. When the selected export profile has no compatible
installed template, the Export surface can explicitly download the one matching the running
editor's release, target, architecture, and build flavor. It accepts only the official GitHub
release hosts, cross-checks the registry entry with `SHA256SUMS`, streams with bounded size, verifies
the archive and descriptor hashes, and installs through the transactional per-user template
registry. Offline users can continue to use `noveltea platform template install <archive>`.

The artifact transaction writes `editor/out/electron-builder/latest-artifact.json`, including the
exact file names, sizes, and SHA-256 hashes. `cmake/PackageNovelTeaRelease.cmake` consumes that
manifest, verifies target identity and hashes, and stages deterministic release names under `dist/`.
It does not scan package directories recursively.

Ordinary local and CI smoke builds require no signing credentials. Windows Authenticode, macOS code
signing, and notarization remain release-infrastructure inputs. Provide electron-builder's signing
environment only in credentialed release jobs; do not place credentials in repository files or the
stage.

<!-- not-in-repo: editor/dist-build-tools tools/ffmpeg editor/out/ build/native-authoring-host/ build/web-editor-preview/ -->
