# Player templates

A player template is a compiled player, without a game. Exporting adds a Project's Runtime Package to it.
This document covers what a template targets, contains and must prove. Making and using templates is in
[Platforms](PLATFORM_EXPORT_SUPPORT.md).

## Targets

| Target | Exports | Graphics and shaders | Player floor |
| --- | --- | --- | --- |
| Windows x64 | Portable ZIP | OpenGL, `glsl-330` | Windows 10 1809 |
| Linux x64 | ZIP or tar.gz, optional AppImage | OpenGL, `glsl-330` | glibc 2.28 |
| macOS arm64 | `.app`, ZIP, optional DMG | Metal, `metal` | macOS 11 |
| Web wasm32 | Folder or ZIP | WebGL 2, `essl-300` | Not fixed yet |
| Android arm64-v8a | APK, AAB | OpenGL ES or Vulkan, `essl-300` | API 24 |
| Android x86_64 | Debug APK for emulators | OpenGL ES or Vulkan, `essl-300` | API 24 |

Any host can assemble the desktop and Web exports. These steps need a particular host:

- macOS: signing, notarization and DMG. `<Name>-export-manifest.json` sits beside the app, because changing a
  file inside it after signing breaks the signature.
- Linux: AppImage, using an installed `appimagetool` or `NOVELTEA_LINUX_APPIMAGE_TOOL`
- Windows: running the exported player
- Android APK and AAB: a JDK, the Android SDK and Gradle, on any host

**The player floor is separate from the CLI and editor floor**, which is higher. Authoring needs glibc 2.36
and GLIBCXX 3.4.30, Windows 10, or macOS 14. Never let an authoring dependency or a newer CI runner raise the
player floor:

- Linux players are built in a pinned glibc 2.28 container, link the GNU C++ runtime statically and get an
  ELF audit.
- Windows players set `NOVELTEA_TARGET_WINDOWS_10_1809` and matching triplet flags.
- macOS players set the deployment target in the preset and triplet.

## Variants

- Each release target has a standard template, ending in `-release`, and an optimized one with debugging
  tools, ending in `-devtools`. Both use `buildFlavor: release`; `playerVariant` tells them apart.
- Web comes threaded (`web-threads`) and single-threaded (`web-single-threaded`). A threaded game runs only
  when every response has `Cross-Origin-Opener-Policy: same-origin` and
  `Cross-Origin-Embedder-Policy: require-corp`. Each export's `DEPLOYMENT.md` says so.

## The descriptor

`template.json` declares the target, Player Runtime API range, build flavor, features, capabilities,
graphics, shader variants, host tools and every file with its size, hash and mode. Its schema is in
`editor/src/shared/project-schema/platform-export-contracts.ts`.

- A template refuses a package outside its API or feature range.
- File modes come from the descriptor, because Windows cannot store them. This keeps Linux and macOS
  executables runnable when they are exported from Windows.

## Licenses and SBOM

`cmake/generate-player-template-metadata.mjs` builds the license files, `licenses/index.json` and the
CycloneDX SBOM. `cmake/player-license-sources.json` tells it which components a player contains.

When a player gains a library, add it to that file:

| Source | Entry | If you forget it |
| --- | --- | --- |
| Pinned download | `fetched` | Packaging fails |
| vcpkg | `vcpkgRuntimeRoots`, `vcpkgNativeRoots` or `vcpkgLinuxRoots`, unless a listed package needs it | **Nothing fails.** The license is missing |
| Emscripten port | `emscriptenPorts` | **Nothing fails.** The license is missing |

- The index, the license files and the SBOM must list the same components and versions.
- License bytes must come from the pinned download, or from a hash-pinned file in `cmake/licenses/`. A
  missing, ambiguous, changed or placeholder license stops the build.
- vcpkg license text is read from the installed package. Do not add copies by hand.
- Leave out host tools, tests and features that were not built, such as Ozz when it is off.
- On Android, an unknown native library needs a source mapping before packaging works.
- A license file is at most 1 MiB, and the index at most 512 entries. Engine licenses may keep form feeds;
  a Project's own notices may not.

Exports carry the same bytes under `licenses/` and in the assets that the in-game viewer reads. Android
APKs and AABs are opened to check the packed bytes, not only the staging folder.

## Certification

Each published template gets a report. The list of checks is in
`editor/src/shared/project-schema/platform-certification-contract.json`:

- Every target: archive and descriptor integrity, runtime files, install, a real export, package hash,
  symbols with the same build ID, licenses, SBOM.
- **Web:** starts in Chromium at `/` and in a subfolder, threaded and single-threaded separately.
- **Windows:** starts, has correct resources, and imports no debug runtime.
- **Linux:** starts as a folder and AppImage, on X11 and Wayland. Dependencies, search paths and glibc are
  audited. Search paths must stay inside the export (`$ORIGIN`).
- **macOS:** starts directly and through LaunchServices, with a closed set of libraries.
- **Android:** package contents, ABI, signature, ZIP alignment and 16 KiB native alignment. An AAB must also
  produce a matching APK.

`scripts/platform-certification-results.mjs` checks the files and writes one proof per check.
`scripts/platform-certification.mjs` builds the report. A missing, failed, duplicate or reused proof blocks
publication.

What a report does not prove:

- Engine features such as input, saves and rendering. Their own tests cover them.
- An Android launch. Extended Qualification starts the x86_64 build in an emulator; nothing in CI starts the
  arm64 build.
- Trusted signing or notarization. CI has no private credentials, so report those as not checked.

<!-- not-in-repo: licenses/ DEPLOYMENT.md -->
