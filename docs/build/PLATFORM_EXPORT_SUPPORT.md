# Android and Web Platforms

## Owns / does not own

Owns what is specific to the Android and Web players: the Gradle project, the browser files, and the player
templates that exports start from.

Folders: `android/` and `web/`.

Does not own:

- **The export code:** `stage_*_export()` in `tools/editor_tool/native_cli_platform_stage.cpp` builds every
  platform's export. It belongs to the [CLI](../editor/CLI.md), but most platform changes reach it.
- **Export dialog and profiles:** [export and packaging](../editor/export/EXPORT_AND_PACKAGING.md).
- **The player app and SDL layer:** `apps/player/` and `engine/src/platform/`; see
  [architecture](../architecture/OVERVIEW.md).
- **The page the editor uses for previews:**
  [preview communication](../editor/preview/ENGINE_PREVIEW_COMMUNICATION.md).
- **Presets, dependencies and CI:** [build](OVERVIEW.md).

## How it works

Every playable game is a **player template** plus a Project's Runtime Package. Exporting never compiles the
engine.

1. A build compiles `noveltea-player` for one platform and architecture.
2. `cmake/PackageNovelTea*PlayerTemplate.cmake` packs it with system assets, licenses and `template.json`.
3. `noveltea platform template install` checks the archive and adds it to the local registry.
4. `noveltea platform export` picks the template that fits the export profile, adds the game, and checks the
   result before replacing an older export.

**Web:** the template holds `player.js`, `player.wasm` and `player.data`. The export adds `index.html`, the
game, icons, a manifest and `DEPLOYMENT.md`, and a service worker if offline play is on. In the browser,
`player_bootstrap.js` downloads and checks the game, and `player_pre.js` hands it to the native player. Saves
live in IndexedDB, through `persistent_fs.js`.

**Android:** the template holds the Gradle project with the native libraries already built. The export writes
the manifest, icons and settings, then runs Gradle for an APK or AAB. It therefore needs a JDK and the
Android SDK, but not the NDK. `MainActivity` starts the player through SDL.

## Main files

Web:

- `web/player_bootstrap.js`: download, checks, progress, retry
- `web/player_pre.js`, `player_bridge.js`: hand-over to and from C++
- `web/persistent_fs.js`: saves in IndexedDB
- `web/video_texture.js`: video decoding, linked by `engine/CMakeLists.txt`
- `web/threading_pre.js`: stops a threaded game without the needed headers
- `web/player_shell.html`: page for an unexported player build only
- `web/widget.html`, `shell.html`, `benchmark_shell.html`: editor preview, sandbox and benchmark pages
- `tools/editor_tool/native_cli_web_shell.hpp`: the page of an exported game

Android:

- `android/app/build.gradle`: SDK versions, properties, native build, assets
- `android/app/src/main/java/org/noveltea/player/MainActivity.java`: entry point and full screen
- `android/app/src/main/AndroidManifest.xml`: manifest for template builds
- `android/benchmark/`: benchmark app

Both:

- `apps/player/CMakeLists.txt`: Web link settings and Android page size
- `cmake/package-android-player-template.mjs`: the Android descriptor
- `scripts/run-web.sh`, `scripts/run-android.sh`: build, export and run

## Common changes

### Change the page of an exported Web game

1. Edit `tools/editor_tool/native_cli_web_shell.hpp`.
2. Make the same change in `web/player_shell.html` if it affects starting the player.
3. For a new file, also add it in `stage_web_export()`, so that it is listed, hashed and cached offline.

### Call JavaScript from the player, or the reverse

1. Add the JavaScript to `web/player_bridge.js`, or a new library linked in `apps/player/CMakeLists.txt`.
2. For a C++ function called from JavaScript, add it to `-sEXPORTED_FUNCTIONS` there.
3. Test both threaded and single-threaded builds.

### Change the Android manifest or permissions

1. Edit the manifest written by `stage_android_export()`. This is the one players get.
2. Keep `android/app/src/main/AndroidManifest.xml` in step, because it is used for template builds.
3. If the export must pass a new value, read it in `android/app/build.gradle` through `generatedValue()`.
4. Update the APK checks in the same function. They accept only the exact permission list.
5. For a permission, also update the capability list there, in the template descriptor and in
   `editor/src/shared/project-schema/platform-deployment.ts`.

### Update an Android tool version

Change it everywhere together: `.github/workflows/build.yml`, the Gradle files in `android/`, and the
`toolchain` entry in `cmake/package-android-player-template.mjs`. Exports read the last one. Bundletool is also
pinned in `scripts/run-android.sh`.

### Change what a template contains or declares

Edit the packaging scripts and the schema together. Follow [Player templates](PLAYER_TEMPLATES.md).

### Add a target

Follow [the steps for a shipped binary](RELEASE_CANDIDATES.md#the-candidate-catalog), then add the export function, the
profile and descriptor schema, and the certification checks.

## Rules

- Never compile the engine during an export. If a game needs different engine code, it needs another template.
- Templates are immutable. Put anything specific to a game in the export.
- Do not raise the lowest supported system version by accident. See
  [Targets](PLAYER_TEMPLATES.md#targets).
- Web code must work with and without threads. Threaded pages need the two isolation headers, and browser
  APIs such as `Blob` reject shared memory.
- On Android, do not start or draw graphics until `isPlayerGraphicsReady()` is true, and recreate the surface
  after a pause. The renderer keeps its own reference to the native window.
- Android native libraries need 16 KiB page alignment.
- On Android, packaged assets are read through SDL, not as files on disk.
- Signing secrets come only from `env:` references in local settings. Never store them in a Project.
- Report a missing host tool or certificate as not checked. Never count it as passed.

## Testing

- Web files: `node --test tests/web/player_bootstrap_tests.mjs tests/web/persistent_fs_tests.mjs`
- Export code: `ctest -R 'native_cli_(platform|macos|android)'` in the build folder. The sources are in
  `tests/tooling/`, and `tests/native_cli/platform_commands.py` runs whole exports.
- Real export and launch, with the target SDK active:

```sh
./scripts/run-web.sh --project tests/projects/feature-lab
./scripts/run-android.sh --project tests/projects/feature-lab/project.yaml
```

- `run-web.sh` serves the game with the right headers. `web.threaded` in the export profile picks the
  threaded or single-threaded player, so test with a profile for each.
- `run-android.sh` installs on a connected device or emulator. Add `--release` for an optimized build.

After changing Android surfaces, use a real device: start from the lock screen, press Home and return, and
lock and unlock.

Nightly [Extended Qualification](EXTENDED_QUALIFICATION.md) runs the emulator tests.

## Read more

- [Player templates](PLAYER_TEMPLATES.md): targets, variants, licenses, certification
- [Release candidates](RELEASE_CANDIDATES.md): which templates ship and how
- [CMake options](CMAKE_OPTIONS.md): threads, devtools and other build options
- [Package export](../runtime/PACKAGE_EXPORT.md): the Runtime Package inside an export
- [License viewer certification](../runtime/certifications/PLATFORM_LICENSE_VIEWER_CERTIFICATION.md)

<!-- not-in-repo: index.html DEPLOYMENT.md player.js player.wasm player.data -->
