# Asset records

An **Asset** is a Project record for a file such as an image, font, sound, video, data file or 3D model. The
record gives the file a stable ID and describes it. The file itself stays in the Project folder.

Lua and shader sources are not Assets. Neither is an [Animation](ANIMATION.md), which refers to Assets.
Loading at runtime is in the [Assets guide](../assets/OVERVIEW.md).

The record shape is
[`authoring-assets.ts`](../../editor/src/shared/project-schema/authoring-assets.ts). Records are in the
`assets` collection.

## Identity and references

- IDs are lowercase kebab-case, made from the file name on import. Replacing the file keeps the ID.
- **Direct references** (`{ $ref: { collection: 'assets', id } }`, or a bare ID in YAML) are followed when
  renaming, deleting, validating and packaging. Use them wherever a record depends on an Asset.
- **Aliases** are extra names, unique in the Project, such as `ui.click`. Use one only where a field expects a
  looser name. Renaming an alias also updates the uses the editor knows.
- Deleting an Asset, or removing an alias, is refused while something uses it. Deleting can be forced.
- `source.path` is always a safe path inside the Project.
- `byteSize` and `contentHash` are optional cached values, not the truth. Code that needs the current revision
  reads the file, and must work without them.

## Kinds

`inferAssetKindFromExtension()` picks the kind from the file extension, and `assetFolderForKind()` gives the
folder for new files. An unknown extension becomes `binary`. Lua and shader files belong in `scripts/` and
`shaders/`.

Folders are only a convention. A file in another folder still works.

**Images** have a linear or nearest `sampling` setting. Linear images get a full mip chain, and nearest images
only the base level. A Material keeps its own repeat setting, but uses the image's filter.

**Audio** can have an `audioLoop` range in whole milliseconds. Without it there is no custom loop. Validation
compares it with the stored length and never decodes the file. Replacing the file keeps it.
See [Audio formats and playback preparation](../assets/LOADING_AND_RESIDENCY.md#audio).

**Data** files are read from Lua with [`Data.load`](../runtime/LUA_BINDING_REFERENCE.md#json-data).

**Video** settings are in [Video preparation](../editor/MEDIA_TOOLS.md) and
[Animation](ANIMATION.md#video-markers-and-replace-source).

**Models** follow [the model rules](../rendering/MODELS.md). For the Asset record:

- `modelDependencies` lists every file the model uses. Import works it out, and validation checks it.
- External images become ordinary Image Assets in the same step.
- A material binding can link Image Assets with `textureOverrides`, and an Engine3D Material.
- A file with only animations can be used as a clip library, but not placed as a Model.
- On a Stage Node, the roots chosen from a model must not overlap. A Node inside the model can be moved only if
  its transform splits cleanly into position, rotation and scale.
- On a Stage Node, `materialOverrides` can hold textures too. If `textureOverrides` on the Node sets the same
  channel, it wins. Settings left out keep the file's value.
- `noveltea asset import <path> --extract-textures` writes the textures out as Image Assets. An image used by
  several channels is written once, and existing bindings are kept.

## Importing

Import copies outside files into the folder for their kind and registers files already under `assets/` where
they are. `noveltea asset import` does the same from the CLI.

- Every import checks the file first. Fonts need a character map and a glyph that loads. Audio and video must
  decode at least one block or frame, within 20 seconds. This does not prove the rest of the file is good.
- Imports, moves and deletes go through the workspace transaction. Never overwrite an existing file.
- Images from an animation file are described in [Raster import](ANIMATION.md#raster-import).

The Project watcher looks for unregistered files under `assets/`. It reads only the start of each file, never
registers or moves one by itself, and shows one notification that can be dismissed. A changed file can prompt
again. **Move to Support** and **Move to Correct Folder** always ask first.

## Localized variants

Images, audio and video can have a different file for some languages. Fonts use language font stacks instead,
and text, data and binary files are not localized.

- Localization maps a language and a base Asset to another Asset of the same kind, or to
  **Use source intentionally**. A language without a mapping uses its parent language.
- Records keep naming the base Asset. `CompiledProject::resolve_asset()` picks the file for the active
  language before requests and cache keys are made.
- A variant remembers the base file it was made for. If the base changes, the variant is outdated.
  **Use source intentionally** never is.

## Speech timing

An Audio Asset with `speechSidecar: true` owns `speech/<asset-id>.json`, its Speech Sidecar. The ID is that of
the physical recording, so a French recording that replaces another Asset has its own file. Texts in several
languages can use one recording, and each has its own timing track.

- The file is strict JSON with the fingerprint and length of the recording, `revealTimingTracks` and an optional
  [`visemeTrack`](#visemes). A timing track
  names a Dialogue, Line, Voice Cue and text locale. Each marker pairs a time in the recording with a displayed
  position, counted from the start of the Voice Cue's span in the units of
  [cue positions](DIALOGUE.md). `locked: true` marks a marker that an author corrected.
- A track also stores a fingerprint of the displayed text and one of the spoken text. It goes stale when the
  recording's bytes, the displayed text or a `[say]` pronunciation changes. Formatting, point commands, moved
  Expressions, gain, pan, ducking and a renamed file do not matter. See
  [ActiveText](../rendering/ACTIVE_TEXT.md) for `[say]`.
- A stale track stays in the file for editing and is left out of the game with a warning. A Voice Cue's
  [`revealSync`](DIALOGUE.md) can make current timing a requirement.
- A declared file that is missing or malformed fails validation. A file without a declaration is only a warning.
- Renaming the Asset, Dialogue, Line or Voice Cue updates the tracks and keeps their fingerprints, markers and
  locks. IDs changed by hand in the files are reported as broken references and never guessed.
- `noveltea speech generate` drafts tracks without a trained model. It finds speech by loudness and spreads the
  spoken text over it. Another aligner can replace it behind `SpeechTimingGenerator`.

- When visemes or timing are made for a new recording, the other tracks stay in the file. Each then names its
  former `recording`, which keeps it stale until it is made again or that recording returns.

### Visemes

`visemeTrack` holds the mouth shapes of the whole recording: the `generator` that made it and up to 32,768
`keyframes`. Each has a `timeMs`, later than the one before, and `weights` above 0 and up to 1 for any of `sil`,
`PP`, `FF`, `TH`, `DD`, `kk`, `CH`, `SS`, `nn`, `RR`, `aa`, `E`, `ih`, `oh` and `ou`. `locked: true` marks a
corrected keyframe.

- The track goes stale only when the recording's bytes change. Text, `[say]` and language never matter.
- An absent viseme has weight 0. Weights change linearly between keyframes, two equal keyframes hold a shape,
  and everything is 0 before the first and after the last. `sample_viseme_track` is the one implementation.
- `noveltea speech generate-visemes` drafts the track from the sound without a trained model, behind
  `VisemeGenerator`. It finds silence, hiss (`SS`, `CH`, `FF`), short closures (`PP`, `DD`, `kk`), nasal hum
  (`nn`) and the five vowels. It never writes `TH` or `RR`, which sound too much like their neighbours.
- Regeneration keeps locked keyframes. Where two locked keyframes follow each other directly, nothing is added
  between them.

The Audio Asset Editor's Viseme lane edits times, weights, holds, and locks through the `speech:<asset-id>`
Save unit. Auto-Generate uses the native acoustic generator on the current recording with the working track's
locked keyframes. Move or unlock a keyframe beyond the replacement recording's end before regenerating.
Import and export use the canonical Speech Sidecar JSON. Viseme import takes only the Viseme Track.
Accepting a repaired track for the current recording, regenerating, importing, and discarding preserve the
Reveal Timing Tracks and their recording associations. The Character Audition Picker shows working edits during
audio playback and scrub. See [Focused previews](../editor/preview/FOCUSED_PREVIEWS.md#time).

A game gets the current tracks as `speech.ntsp`, next to the packaged recording. The runtime reads it with the
Voice, in the same request and lease, and never from the audio callback. See
[Runtime packages](../runtime/PACKAGE_EXPORT.md). A focused preview does not carry speech timing.

## Attachments

Any Asset can list supporting files in `data.attachments`: a distribution notice, an authoring source, a
reference or another file. They are not Assets.

- The author states the purpose. Never guess it from the name or extension, and never treat a file as a
  license because of its name.
- Several Assets can share a file, but one Asset can list it only once. Local, generated and version control
  folders are not allowed.
- Imported attachments go into `support/licenses/`, `support/sources/`, `support/references/` or
  `support/other/`. An identical file is reused, and any other name clash gets a new name.
- Removing an attachment, or undoing one, never deletes the file.
- Save As and `.ntproject` bundles include every attachment. An `.ntpkg` includes only distribution notices,
  for the Assets it packages, as plain UTF-8 text.
- Moving a file updates every record that names it in one transaction, and clears the undo history, because
  undo could bring back a path that no longer exists. Attachment edits must be saved before a move.

An authoring source also stores `sourceBaselineHash` and `assetBaselineHash`. If the source changes and the
Asset does not, the editor warns that the Asset may be outdated. **Acknowledge revision** or replacing the
Asset clears it. Each Asset has its own baselines, even for a shared source. A link without baselines is shown
as untracked, not as up to date. A missing attachment is reported until it is restored, relinked or removed.

## Embedded metadata

The Asset page can show metadata inside images and MP3 files. It is read from the current file and is never
copied into the Project.

- C2PA claims are shown as `unverified`, because the signature is not checked. The interface must not call them
  verified.
- Finding a ComfyUI workflow does not prove ComfyUI made the file. Prompts and settings are read only from
  graphs with NovelTea's own `noveltea.*` markers, never guessed from other graphs.
- Limits are in `asset-metadata-inspection-service.ts`. A value over the limit, or binary data, appears as a
  row with its size. Partly unreadable metadata shows a warning, not an empty page.
- View state such as open rows and scrolling belongs to the tab, and is dropped when the file changes.

## Audio loop preview

The waveform and **Test Loop** use Web Audio, so they do not prove how the native player loops. FFmpeg decodes
the file against a fixed memory reservation, because the length in a file header cannot be trusted. If
decoding is refused, the loop can still be edited as numbers.

## Preview staging

A focused preview receives only the Assets and shader outputs it uses. They are checked and published as
described in [focused previews](../editor/preview/FOCUSED_PREVIEWS.md). Font entries keep both
the Asset ID and the staged path, so a preview can use a font without published font settings.

## Where the code is

| Work | Code |
| --- | --- |
| Schema, kinds, folders | `editor/src/shared/project-schema/authoring-assets.ts` |
| Alias uses | `editor/src/shared/project-schema/authoring-asset-references.ts` |
| Commands (`asset.*`) | `editor/src/renderer/project/asset-operations.ts` |
| Asset page | `editor/src/renderer/editors/assets/` |
| Import, discovery, attachments, metadata | `asset-import-service.ts`, `project-asset-audit-service.ts`, `project-asset-attachment-service.ts` and `asset-metadata-inspection-service.ts` in `editor/src/main/services/` |
| Import checks | `font-import-validation-service.ts` and `media-import-validation-service.ts`, in the same folder |
| Speech timing | `authoring-speech.ts` in the schema folder; `speech_semantics.cpp`, `speech_timing_generator.cpp` and `viseme_generator.cpp` in `tools/project_authoring/`; `prepared_speech.cpp` and `viseme_track.cpp` in `engine/src/core/` |
| Native references and compiling | `semantic_graph.cpp`, `native_runtime_artifact.cpp` and `native_runtime_physical.cpp` in `tools/project_authoring/` |

## Checking a change

Run the matching tests in `editor/src/renderer/test/`: `authoring-assets`, `asset-operations`,
`asset-attachments`, `project-asset-discovery`, `asset-metadata-inspection-service` and
`authoring-localized-assets`.
