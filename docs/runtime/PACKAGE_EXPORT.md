# Runtime packages

<!-- not-in-repo: build/ -->

What is in an `.ntpkg` file, how it is made, and how a player opens it. Export settings and platform builds
are in [Export and packaging](../editor/export/EXPORT_AND_PACKAGING.md).

## What is in a package

A package is a ZIP file with safe relative paths:

| Entry | Contents |
| --- | --- |
| `manifest.json` | Identity, display, accessibility, platform data, required features, and every file with its size and checksum |
| `game` | The compiled Project |
| `shader-materials.json` | Shader and Material data, when the game has any |
| `localization/<locale>.json` | Text for each language |
| Asset files and shader binaries | Only what the package needs |
| `assets/.prepared-media/` | Prepared video, masks and movie sound, with their own `manifest.json` |
| `assets/.prepared-audio/` | Seekable FLAC files prepared from Ogg and M4A Audio Assets |
| `assets/.prepared-audio/<asset-id>/speech.ntsp` | Speech timing and visemes of the recording `<asset-id>.<extension>` beside that folder |
| `assets/.prepared-models/<asset-id>/` | `model.ntpm` and its images |
| `licenses/` | Notices from the Project, listed in `licenses/index.json` |

- Only the current format is read. There is no fallback for older packages.
- `game` never contains the file list or shader data.
- Prepared media and models are private data. They are not an authoring format, and authored records never name
  them.
- An Audio Asset with speech timing or visemes has `speechTiming: true` in `game` and is always packaged under
  `assets/.prepared-audio/`, even when it needed no conversion. Only current timing for the packaged languages
  is written, and none for a Voice Cue with `revealSync` set to `off`. A current Viseme Track is always written.
- `speech.ntsp` starts with a version, its total size, the recording's identity and length, and a list of typed
  sections: 1 for text timing and 2 for visemes. Each type appears at most once, in that order. A viseme keyframe
  is a `uint32` time, a `uint32` count and that many pairs of `uint8` viseme ID (0 to 14) and `uint8` weight,
  rounded from `weight * 255`. The reader rejects the whole file on any error in it.
- Source videos, Speech Sidecars, raw glTF files and engine license notices do not belong in a package.

### Features

`required_features` lists optional engine features the game needs: `spatial-3d`, `model-3d`, `model-3d-ozz` and
`model-3d-vrm`. The compiler works them out from the Stages and Models the game can reach, and an unused Model
Asset adds nothing. The player compares them with `player_compiled_features()` in
`engine/src/core/player_bootstrap.cpp`, and export compares them with the template's `compiledFeatures`. They
are separate from operating system capabilities.

Any attached Model that has a clip moving its Nodes needs `model-3d-ozz`, even if that clip is excluded. A build
without Ozz can still prepare Models that only have morph clips.

### Notices

`distributionNotices` in the Project Settings are always included. An Asset's `distribution-notice` attachments
are included only when that Asset is in the package.

- Notices are `.txt` or `.md` files inside the Project, in valid UTF-8, up to 1 MiB each.
- They are copied byte for byte and shown as plain text.
- A shared file is included once. Two different display names for one file block the export.
- A notice that changes between preparing and writing the package is an error.

## Making a package

1. The compiler makes the game data (`tools/project_authoring/native_runtime_artifact.cpp`).
2. `prepare_native_runtime_physical()` in `native_runtime_physical.cpp` prepares models and shaders, and
   `native_runtime_media.cpp` prepares video. All of them use the same source revisions.
3. `ProjectPackageWriter` in `engine/src/core/package_export.cpp` writes the ZIP file.

- Preview, Play and every export use the same compiled bytes. Preparation adds files and metadata, and must
  never rebuild gameplay data.
- An error in the game blocks Play and export. An error that only concerns one platform blocks neither Play
  nor the `.ntpkg`.
- Video is packaged only for the selected languages. Languages that use the same file share one copy. A picture
  or mask that nothing selects is an error.
- Changed sources or damaged cache entries fail preparation. Discard the entry and prepare it again.

### Storage

Each entry is stored as `auto`, `stored` or `compressed`. Music and other long sounds are read directly from
the ZIP file while they play, so audio Assets are always `stored`. The compiler lists them in
`requiredSeekablePaths`, and the writer refuses a package where one is missing or compressed. Do not decide this
from a folder or extension.

## Opening a package

`engine/src/boundary/running_game_loader.cpp` loads a package, and `compiled_package.cpp` and
`compiled_package_codec.cpp` in `engine/src/core/` check it. A game starts only after all checks pass. The loader
rejects:

- unsafe, duplicate, missing or unlisted files
- an unknown format or version, or an identity that does not match
- a wrong size or checksum
- incomplete shader, Material, video, model or notice data
- speech timing that is missing, or that the game data does not declare
- game data with broken references, or Lua that fails its checks

`ZipAssetSource` reads the file:

- It keeps the opened file and its index, and never unpacks the whole archive.
- Replacing the file on disk affects only a new mount. Readers that are already open keep the old one.
- Stored entries can be seeked. Compressed entries are streamed.
- Each long sound opens its own reader on the source it was prepared from.

Startup reads metadata, the game and language files one at a time. Only the source text and the active
language stay loaded. Changing language prepares the new text before the switch.

### Web

`web/player_bootstrap.js` downloads the package and checks its SHA-256. It then hands the bytes to C++ once and
drops its own reference. The package is never copied into Emscripten's file system. A failed download can be
retried, but a wrong checksum, config or package cannot. The compressed package stays in memory for the whole
session.

## `player.json`

The player config names the package and sets the display name, storage names, start language and
[asset memory](../assets/ASSET_MEMORY_PROFILES.md). Its schema is
`editor/src/shared/project-schema/platform-export-contracts.ts`, and `player_bootstrap.cpp` reads it.

- `assetMemory` holds final numbers. When it is missing, the player uses Balanced for its platform.
- Window shape and orientation come from the reference resolution when a platform is staged. They are not
  stored in the game.
- Platform export checks the prepared package against its profile, sources and hash before using it. Never skip
  this check for a stale result.

## Checking a change

- `noveltea_content_tests`: compiled packages, writing and storage, player config
- `noveltea_asset_tests`: loading a package and reading ZIP files
- `tests/web/player_bootstrap_tests.mjs`: Web startup
- `node scripts/check-localized-video-package.mjs`: language selection for video. It needs the CLI, the pinned
  FFmpeg and the Feature Lab models.
- `ctest --test-dir build/linux-debug -R '^native_cli_model_(staging|render_boot)$'`: models, from a Project
  to a running player. Build `noveltea-focused-preparation-certify` and `noveltea-player` first.
