# Asset Entity

## Purpose

Asset records describe imported/runtime project resources such as images, fonts, audio, video, text/data files, and opaque binary files. Assets provide stable IDs, safe project-relative source paths, aliases, metadata, and preview information used by the editor and later runtime/package export. Lua and shader source are source files, not Asset records.

This document covers the new authoring asset model. It does not describe the old NovelTea asset manager as a compatibility contract.

## Current Status

Assets are implemented as a typed authoring collection in the editor. The Assets editor can inspect asset metadata, manage aliases, show usage information, request previews/thumbnails, reimport asset metadata, and block deletion when references or alias usages exist unless forced. Image Asset details also inspect intrinsic metadata directly from the current source bytes through the active Project-session Asset authority; exhaustive embedded metadata is editor inspection state and is not copied into the Project document.

The engine has a runtime `AssetManager` with namespace mounting, project/system/cache-style logical
paths, typed loader bindings, asynchronous request/prefetch orchestration, residency accounting, and
resource alias resolution. Prepared font, texture, shader-program, material, and audio resources are
published as leases; the old synchronous prepared-resource facade is not a compatibility surface. The
editor authoring asset records are converted into package file entries during export; runtime alias
metadata is still a separate lower-level system.

Audio Asset details edit the optional loop range as one undoable record-field change.
The waveform preview uses authorized, revision-checked original Asset IPC rather than renderer
fetch. Container metadata supplies a preliminary Float32 reservation at the actual Web Audio
sample rate; it is not trusted as a decoder output bound. The private media tool streams decoded
PCM against that reservation, rejects excess output, and delivers only a complete, exact-length
Float32 WAV for Web Audio. This prevents a malformed compressed or container duration from
allocating excess renderer PCM; all formats use the same bounded path. Ordinary playback still
uses the original Asset URL. All Asset tabs share a 128 MiB reservation budget and one in-flight
decode. Reservations survive canceled
in-flight work until settlement. Only compact peaks are cached (64 content revisions).
When decoding is refused, numeric loop editing and ordinary audio playback remain available if
the original Asset transport permits playback; an unavailable source has numeric editing only.
Test Loop auditions the authored seam in Web Audio, not native runtime loop continuity.

Raster Animation is intentionally not another Asset kind. A first-class Animation references ordinary
Image Assets for its frames, while presentation sites select an Image Asset or Animation through the
canonical Visual contract. Phase 1 does not retain sprite-shaped presentation aliases around Asset IDs.

## Collection

Asset records live at:

```json
/assets/{assetId}
```

The record uses the standard authoring record wrapper. Asset-specific data lives in `record.data`.

```ts
interface AssetData {
  kind: AssetKind;
  source: {
    type: 'project-file';
    path: string;
  };
  aliases: string[];
  attachments?: Array<{
    path: string;
    purpose: 'distribution-notice' | 'authoring-source' | 'reference' | 'other';
    displayName?: string;
  }>;
  mimeType?: string;
  extension?: string;
  byteSize?: number;
  contentHash?: string;
  importedAt?: string;
  originalName?: string;
  originalPath?: string;
  audioLoop?: { startMs: number; endMs: number };
  preview?: {
    thumbnailRevision?: string;
    width?: number;
    height?: number;
    durationSeconds?: number;
  };
}
```

Audio Assets may carry optional `audioLoop` markers, expressed as whole milliseconds with
`0 <= startMs < endMs`. Ordinary validation checks the metadata and, if available, the cached
`preview.durationSeconds`; it does not decode the audio source to determine its length. The
compiler preserves the markers only when present. Absence represents no custom Asset loop range.
Reimporting an audio Asset preserves its authored markers.

## Identity Rules

Asset IDs use the project entity ID format:

```text
lowercase kebab-case, starts with a letter, contains only letters, numbers, and hyphens
```

Asset IDs generated from filenames normalize the basename, remove accents, lower-case it, replace non-alphanumeric runs with hyphens, and prefix with `asset-` if needed to start with a letter.

Asset aliases use a separate alias format:

```text
starts with a lowercase letter; contains lowercase letters, numbers, dots, underscores, or hyphens
```

Examples:

```text
ui.click
character_iris.neutral
bg-opening
```

Aliases are project-global and must be unique across assets.

## High-Level Model

### First-class attachments

Every registered Asset kind may hold explicit `data.attachments` relationships to existing
physical Project files. Each entry records a normalized Project-relative `path`, a purpose
(`distribution-notice`, `authoring-source`, `reference`, or `other`), and an optional `displayName`.
An Authoring Source association also records optional exact-byte `sourceBaselineHash` and
`assetBaselineHash` (`sha256:<hex>`). The baselines belong to that Asset's association, not the
shared source path: two Assets referencing the same working file can have different revisions.
The file is not another registered Asset, is never auto-classified as a license from its filename,
and may be associated with multiple Assets without duplication. One Asset may use a given canonical
path only once. Unsafe traversal, absolute/drive paths, local/generated trees, and VCS paths are
rejected by the schema and Project-session file authority.

The Asset inspector groups attachments by purpose. Authors may link an existing Project file in
place or import one or more external files by copying into `support/licenses/`, `support/sources/`,
`support/references/`, or `support/other/`, respectively. The target directory is editable but must
remain Project-contained. Imports reuse matching byte-identical files; incompatible collisions get
unique filenames, with no overwrite. File-copy batches commit through the Project Workspace
transaction boundary. A file's purpose is explicit, not inferred from a `.txt` or other extension.
The inspector offers bounded UTF-8 text preview, Open/Reveal, name and purpose changes, reverse
usage navigation, relinking for missing files, association removal, and one undoable command to
associate a single file with multiple Assets. Undoing or removing a relationship never deletes the
physical file. Reimporting an Asset preserves its attachments.

The Project Workspace watcher observes all saved attachment paths, including paths outside
`assets/` and `support/`, and reports missing references against the owning Asset in Problems.
Unassociated files under `support/` are ignored by the watcher and do not enter Project
source-change reconciliation. Only explicit attachment relationships register those paths.
On link/import/relink, the Inspector captures the physical source and Asset byte hashes.
Source-only byte changes produce a persistent, nonblocking *possibly outdated* diagnostic
against each affected Asset; changing only timestamps does not warn. The Inspector offers
**Acknowledge revision** as an undoable, manually saved Asset edit. Asset reimport also advances
the baselines for that Asset. External changes to an Asset's physical bytes advance only that
Asset's baselines using a revision-checked workspace transaction; other Assets sharing the same
source remain outdated until individually updated or acknowledged. Associations predating the
baseline fields are reported as untracked until explicitly acknowledged rather than silently
assumed fresh. Missing files retain their separate repair diagnostic. Hashes and warnings are
rebuilt from saved associations when reopening the editor.
Missing-attachment diagnostics are checked on Project reopen and recomputed across all saved
associations after watcher batches, so unrelated file changes cannot erase an unresolved warning.
Restoring the file, relinking, or removing its association clears the warning.
The inspector also refreshes missing-file state and previews and offers manual Relink.
Project-owned attached files are copied by Save As and included
in portable `.ntproject` bundles, regardless of purpose. These attachments are not automatically
runtime Assets and are not shipped with `.ntpkg` merely because they are associated; distribution
notice packaging is a separate explicit export concern. The main-owned `move-attachment` Project
source operation commits the physical move and every referencing saved Asset source/attachment path
in one transaction. The inspector requires attachment edits to be saved first, so pending editor
associations cannot silently diverge from the authoritative Project snapshot.
Ordinary Project source-file moves also rewrite matching saved Asset source and attachment paths. Because physical
file moves are non-undoable Project Workspace transactions, the editor invalidates the prior
command-history stack after a successful move so Undo/Redo cannot resurrect nonexistent paths.

An asset record does not embed file contents. It points to a safe project-relative source path and stores metadata collected during import or reimport.

The editor uses assets as stable referenced records. Components may reference an asset directly with `$ref`, or they may use an alias string where a looser resource binding is appropriate.

At runtime, the asset manager works through logical asset paths and typed loaders. Export is responsible for copying project asset files into package paths and translating authoring references into runtime-usable paths or metadata.

### Localized physical realizations

Image, audio, and video Assets may opt into locale-specific physical realizations without changing their semantic Asset ID. Localization stores sparse mappings by target locale and semantic base Asset. Each mapping is either `Use source intentionally` or a reference to another ordinary Asset of the same kind. Locale inheritance uses the same explicit authoring `parentLocale` chain as Message translation authoring; an explicit `Use source intentionally` mapping stops inheritance for that Asset.

Localized variants carry a fingerprint of the semantic base Asset content identity plus origin/review metadata. Replacing the base content makes an independently authored variant Outdated; `Use source intentionally` always follows the current base content and therefore remains Current. Fonts are not localized through this mechanism because locale font stacks already select them. Text/data and binary Assets are not implicitly localized. Lua and shader source are outside the Asset model entirely.

Compiled gameplay and presentation references continue to name the semantic base Asset. The compiled Asset resource carries locale realization metadata, and `CompiledProject::resolve_asset()` selects the effective physical Asset for an active locale. The structured mandatory/prefetch dependency index performs that resolution before typed requests and cache/residency keys are formed, so residency tracks the physical locale realization without creating a second localization-only Asset runtime.

## Data Model

`kind` is one of:

```text
image
font
audio
video
text
data
binary
```

`source` is currently always a project file source. `source.path` must be safe and project-relative.

`aliases` are alternate stable logical names used by reference scanners and some runtime-facing resource workflows.

Image assets additionally carry `sampling`, with `linear` as the authored/runtime default and
`nearest` for pixel art. New image imports write the default explicitly, older records that omit the
field resolve as `linear`, and reimport preserves the authored choice.

`mimeType`, `extension`, `byteSize`, `contentHash`, `importedAt`, `originalName`, and `originalPath` are metadata from import/reimport. `byteSize` and `contentHash` are optional cached metadata, not source authority: Project-session consumers that need a current revision derive size/hash from the contained source file and must not require these fields to be present or current.

`preview` stores thumbnail/media metadata such as revision hash, image dimensions, or audio duration.

## References

Many component schemas reference assets directly with `$ref` objects, for example:

```ts
{ $ref: { collection: 'assets', id: 'opening-background' } }
```

Asset aliases are scanned separately by the authoring asset reference helpers. Alias rename operations rewrite known alias usages across the project.

The example above is normalized TypeScript/JSON. Physical Project YAML spells
single-target Asset references as bare IDs; the source projection restores the
typed wrapper for reference indexing and compilation.

Direct asset references currently appear in layouts, material textures, characters, rooms, scenes, and tests. Shader stages use normalized shader source-file paths rather than Asset references. Additional components should use direct `$ref` records when delete/rename/reference safety matters.

## Defaults

Assets are normally created by import rather than by generic empty entity creation. The headless `noveltea asset import <path>...` command registers files already under `assets/` in place and copies other files into the appropriate Asset directory. `assetDataFromImportMetadata()` creates data from import metadata and preserves fields such as kind, project-relative path, aliases, image sampling, MIME type, extension, size, hash, import timestamp, original name, original path, and preview thumbnail revision.

The import operation creates one authoring record per imported asset with:

- unique asset ID generated from filename;
- label based on filename without extension;
- tag containing the inferred asset kind;
- data produced from import metadata.

## Type Detection

Asset kind is inferred from extension:

- images: `.png`, `.jpg`, `.jpeg`, `.webp`, `.gif`, `.bmp`, `.svg`;
- fonts: `.ttf`, `.otf`, `.woff`, `.woff2`;
- audio: `.mp3`, `.ogg`, `.wav`, `.flac`, `.m4a`;
- video: `.mp4`, `.webm`, `.mkv`, `.mov`, `.m4v`;
- text: `.txt`, `.md`, `.rml`, `.rcss`, `.css`;
- data: `.json`, `.toml`, `.yaml`, `.yml`, `.csv`;
- models: `.glb`, `.gltf`;
- otherwise `binary`.

Asset kind also maps to default project folders such as `assets/images`, `assets/fonts`, `assets/audio`, `assets/video`, `assets/text`, `assets/data`, `assets/binary`, and `assets/models`. Lua and shader extensions are source-code inputs under `scripts/` and `shaders/`; Asset import does not classify them as semantic Assets.

### Model Assets

Native model import preserves the source topology beneath `assets/models/<id>/` when
copying an external source. GLB must be self-contained. glTF may reference local buffers
and images, but remote, escaping, and missing dependencies fail admission. External images
are registered as ordinary Image Assets in the same transaction. The optional
`modelDependencies` array lists the exact consumed Project-relative files for portable
export and source observation; it is derived at import and validated against the model.
The physical source hash remains the ordinary Asset `contentHash`; model inspection
reports a composite `sourceRevision` covering every consumed dependency.
Host preparation bounds expanded animation keyframe data and total decoded
RGBA8 texture data independently at 256 MiB each, including sources that
reuse sparse accessors or highly compressed images. PNG and JPEG payloads
must pass structural checks and decode successfully before import.
Shared scene and animation metadata is also bounded: 4,194,304 aggregate
scene/node memberships, 1,048,576 scene/clip pairs and 4,194,304 clip/root
memberships; aggregate sparse-index validation is limited to 64 MiB.

Optional `modelBindings` entries carry a unique `bindingKey`, a `kind` of
`node`, `clip`, or `material`, and an explicit source selector. Node selectors use
`scene` and `path`, clip selectors use `clip`, and material selectors use
`sourceMaterial`. Each name selector is an object with `name` and an optional zero-based
`occurrence`. Ordinal-dependent bindings also require `sourceRevision`; changed
source bytes cause a stale-binding diagnostic rather than silently retargeting them.
Material bindings may carry ordinary Image Asset references in a sparse `textureOverrides`
mapping keyed by `baseColor`, `metallicRoughness`, `normal`, `occlusion`, and `emissive`.
An optional `material` reference selects an Engine3D Material for that slot.
The Model Asset inspector edits the Material and all five Image channels in
one binding transaction. The Model occurrence inspector can specialize the
slot's Material, texture channels, alpha mode, cutoff and sidedness; clearing
an override restores inheritance. Model Stage import includes the same
default-light opt-out as new World3D Stage creation.
These bindings can address texture-free materials as well. Model Assets
themselves are not localizable.

The Editor Model inspector reads host-prepared metadata for the active working
Project. Binding repairs preserve the public key; users explicitly choose the
intended target and confirm ordinal selectors against the inspected source revision.
The Stage import review uses the same native glTF import planner as the CLI.
Stage creation and any additional bindings are submitted together through the
Editor CommandBus, rather than modifying the saved Project from the planner.

A World Stage or Composition node can carry one static `model` attachment as its
primary drawable. An Input Region, Drop Surface or Stage Controller can share that
node. The following Stage excerpt selects an authored scene and a subtree.

```yaml
- id: desk
  model:
    asset: office
    scene: Main
    roots: [Desk]
    textureOverrides:
      Wood: {baseColor: oak, normal: oak-normal}
    materialOverrides:
      Wood: {material: wood-toon, alphaMode: opaque, doubleSided: false}
    nodeOverrides:
      Drawer: {position: [0, 0, 0.1]}
  inputRegion:
    modelNode: Drawer
    shape: box
    minimum: [-0.2, -0.1, -0.1]
    maximum: [0.2, 0.1, 0.1]
```

Selectors use unique names or Model Binding keys. Omit `scene` for the default or
only scene. Omit `roots` for the entire scene. Selected subtrees must be disjoint.
Slot shading starts with the imported glTF material and its textures. An Asset binding
may select a default Engine3D Material and linked Images; occurrence `materialOverrides`
may replace that Material and override its parameters and named samplers. Per-channel
occurrence `textureOverrides` take precedence over Asset-linked Images and standard
sampler assignments. They may also be nested inside an occurrence material override;
the top-level channel map wins if both are supplied for the same slot and channel.
Absent alpha mode, cutoff, and double-sided settings inherit the glTF slot.
The default `rootTransformMode` is `model-owned`. Use `stage-owned` only after
lifting a single decomposable root's rest transform onto the Stage Node. The
occurrence then evaluates that root at identity and rejects local overrides or
non-excluded clips targeting it. `excludedClips` stores the clip selectors omitted
from this occurrence. Local overrides require a decomposable node and support
`position`, `rotationDeg`, `scale` and optional `mode: additive`.

An explicit World Input Region may use `modelNode` to track a unique Model
Node name or binding in the selected occurrence. Its authored rectangle or
box is interpreted in that Model Node's local space, including parent Model
transforms. Imported mesh geometry and bounds do not provide gameplay hit
volumes. An ambient-clock Model Clip cannot write to the tracked node or
any of its Model-local ancestors; gameplay-clock playback is required for
those channels. The rule applies to both initial and subsequently restored
or requested playback.

Use `noveltea render model <asset-id> --output model.png` to frame the default or
only scene, or `noveltea render stage <stage-id> --output stage.png` to inspect
an authored scene selection, camera, pose and texture overrides.

`noveltea asset inspect <id>` (also `entity inspect assets <id>`) reports current
scene, node, clip, camera, material, image, dependency and binding metadata. Use
`asset import --extract-textures <path>` for explicit extraction; for an already
imported self-contained model, pass its Project source path. Extraction preserves
existing authored bindings and writes newly extracted image records and updated
bindings together. The import extracts all five applicable PBR channels, reusing a
single Image Asset for channels that share the same source image. Base color and
emissive channels use sRGB, while metallic/roughness, normal, and occlusion use linear
sampling; the same physical image may therefore have distinct GPU realizations.

## Validation

Asset validation currently checks:

- asset data parses as `AssetData`;
- `source.path` is a safe project-relative path;
- aliases are non-empty and match the alias pattern;
- aliases are not duplicated within the asset;
- aliases are not assigned to multiple assets.

Component validators perform kind-specific warnings. For example, character sprite refs and room background refs warn when the target asset is not an image, while RML/RCSS Layout Asset sources warn on unexpected extensions or non-text-like Asset kinds. Lua and shader source validation uses source-file path and compiler/source-analysis contracts instead of Asset-kind checks.

The parallel native Project authoring certification (#488) additionally exercises the generated
Asset schema refinements, attachment paths/duplicates, source-file presence and containment,
alias uniqueness, and localized Asset target compatibility. These checks operate on tracked
metadata and filesystem entries without decoding or hashing binary Asset payloads during an
ordinary Project open or scoped YAML Save. The native physical-Asset watcher tracks filesystem
metadata as a change hint, separate from exact tracked-YAML source revisions; authoring/import
services remain responsible for explicit content-hash verification when media bytes matter.
This certification path does not yet replace production TypeScript validation.

## Command Behavior

Asset-specific commands are command-backed and produce JSON patches:

- `asset.importFiles` adds imported asset records. Animation imports may also add one canonical
  Animation record in the same command; normalized PNG frames are ordinary Image Assets, while
  byte-preserved originals are binary source Assets. See [Animation raster import](ANIMATION.md#raster-import).
- `asset.assignAlias` validates and adds an alias to an asset.
- `asset.removeAlias` refuses removal when alias usages exist.
- `asset.renameAlias` rewrites the alias owner and known alias usages.
- `asset.reimportFile` replaces asset metadata while preserving aliases.
- `asset.deleteAsset` refuses deletion when stable references or alias usages exist unless forced.

Generic entity commands can still update metadata such as label, tags, color, parent, and sort key.

## Editor Behavior

### Discovery and organization

The Project Workspace watcher triggers the existing `auditProjectAssets` service, which enumerates
unregistered physical files under `assets/` but does not register or move them automatically.
Routine discovery checks at most 4 KiB of each candidate's header for recognized image, font,
audio, and video signatures; inspection is limited to six concurrent files and uses one shared
file-stability settle interval per batch. This is a suggestion filter, not a substitute for
validation when explicitly importing a file. Large originals are not embedded as discovery previews.

Explicit Project-file registration and file-picker import/reimport validate before admitting an
Asset. Fonts (`.ttf`, `.otf`, `.woff`, `.woff2`) are inspected through NovelTea's native
FreeType tooling, requiring a Unicode character map and a loadable glyph; CLI Asset imports
use the same inspection. Audio/video files are checked with the private FFmpeg tool used
for media preparation: the editor asynchronously demuxes the file and decodes one audio block or
video frame, requiring actual decoded output. The probe has a 20-second limit and provides an
actionable error if the media tool is unavailable or the source is undecodable. This deliberately
does not decode the whole stream; later corruption remains a runtime/preparation concern. Routine
workspace discovery still performs only its cheap bounded signature inspection.

Recognized media produces one dismissible, nonmodal notification. Dismissals are held in local
editor storage by Project file path and file size/modified-time revision; unchanged candidates stay
quiet on reopen, and changed/new revisions can prompt again. The status bar always offers manual
access to the same unregistered-file dialog. Its **Other Files** view includes text, data,
unrecognized media, and miscellaneous files, none of which causes a notification by itself.
Text/data and binary files can still be registered explicitly. Registered Asset sources and
attached Project file paths are excluded from discovery.

The dialog suggests **Move to Support** for unregistered nonmedia under `assets/` and **Move to
Correct Folder** for validated media in mismatched folders. These are explicit confirmed operations
using the Project Workspace transaction boundary, with absent-destination preconditions; existing
targets cannot be overwritten. Folder conventions are advisory, and neither source contents nor
filename imply a license or any attachment purpose. Support material is not automatically registered
or packaged by this workflow.

The Assets editor shows metadata, aliases, stable reference usages, alias usages, deletion safety information, and an asset preview panel. Image records also expose a Linear/Nearest sampling control. Alias management is local to the asset editor, with explicit assign/remove/rename operations.

The noncompact Asset preview asynchronously requests embedded-media metadata by Project session and Asset identity only. Main reuses the original-Asset containment, regular-file, byte-size, and SHA-256 authority before parsing. Image inspection normalizes useful image-container properties, PNG textual chunks, JPEG comments, parsed TIFF/EXIF fields, complete XMP packets, binary descriptors for embedded ICC/IPTC/Photoshop/gain-map payloads, and bounded C2PA/JUMBF assertions into ordered namespace groups with deterministic structural identities. Textual values that are valid JSON are identified for structured display, and parsed results are cached by content hash. Unsupported Asset kinds, empty metadata, trust/source failures, partial extraction, and loading are explicit UI states. The embedded metadata section remains separate from import/reimport bookkeeping such as original filename, MIME type, and import time.

C2PA recognition is conservative and separate from raw metadata extraction. Known OpenAI claims may identify provider `OpenAI` and model `gpt-image` when the claim generator and creation action provide that evidence; known Google claims may identify `Google Generative AI` and a later `SynthID` edit without inventing a model name. Recognition records stable provider/tool/model IDs and may retain multiple provenance stages. The built-in parser does not perform cryptographic C2PA verification, so its trust state is explicitly `unverified`; the UI may summarize such embedded claims but must not call them verified. A future validating backend can upgrade the trust state without changing the renderer-facing provenance shape.

ComfyUI identification and semantic recognition are deliberately separate. API-shaped `prompt` metadata and recognized ComfyUI UI-workflow shapes can identify the presence of ComfyUI workflow metadata without claiming that ComfyUI generated the media. Generation semantics are interpreted only from executed PNG `prompt` graphs carrying the fixed NovelTea-owned `noveltea.*` markers, with a narrow marked API-graph fallback for `workflow`. The executed graph is preferred when both are embedded, while both values remain independently visible as raw metadata. Recognized prompt and negative prompt are presented prominently and copyably; long values are compact by default and expandable. Marked model, seed, steps, CFG, width, and height may become compact generation facts. `noveltea.model` marks the node containing the primary generation-model identifier; bundled Flux 2 Klein workflows use it on their UNET loader. Unmarked third-party ComfyUI graphs are not traversed heuristically for prompts or models.

The initial audio-inspection path supports MP3 Assets through the same Project-session Asset authority and normalized metadata contract. It exposes ID3v2.3/v2.4 text frames (including exact `TXXX:<description>` names), retains non-text or otherwise undecoded ID3 frames as binary descriptors instead of dropping them, detects JSON-valued user text such as embedded ComfyUI `prompt` and `workflow` payloads, and reports MPEG codec/version/layer/sample rate/channels/average bitrate/duration properties from parsed audio frames. Generic ComfyUI workflow presence in audio is identified only as workflow metadata; it does not create generation provenance or introduce an audio-specific `noveltea.*` semantic vocabulary. Recoverable malformed ID3 data yields the successfully decoded metadata plus a partial-decode warning.

The exhaustive inspector is read-only and designed for metadata-heavy files. Groups stay visible while a compact filter matches namespace, exact key/tag, and textual values. Rows remain single-line until an expandable value is selected; ordinary text then uses a bounded scrollable region, while JSON is pretty-printed into a read-only vertically resizable textarea with internal scrolling. Expanded values expose Copy without placing permanent actions on every collapsed row. Binary fields remain represented as type/byte-size descriptors rather than byte dumps. Individual decoded text values are capped at 8 MiB and aggregate decoded text returned to the renderer is capped at 16 MiB; entries beyond those limits remain present as stable rows with byte size and limit reason instead of being silently dropped. EXIF decoding reserves a conservative budget before allocating text or numeric arrays, including repeated references to the same payload; oversized values remain descriptors even when their encoded bytes are small. Partial-decode and aggregate-limit conditions are explicit normalized warnings.

Asset-detail workbench tab state owns metadata-viewer presentation state rather than Project content. It captures the outer Asset-editor scroll plus metadata filter text, prompt/negative-prompt expansion, expanded metadata item IDs, each expanded viewer's inner scroll position, and resized JSON textarea heights. Metadata-specific state is tagged with the Asset content hash and is restored only when that hash still matches; a changed Asset revision discards the nested metadata state while general Asset-tab state such as outer scroll can still restore independently. Outer scroll restoration stays pending until asynchronous metadata and restored viewer heights have rendered; wheel, touch, pointer, or keyboard interaction cancels the pending restoration. Metadata item IDs are structural and deterministic for identical bytes, so restored expansion and scroll state do not depend on display labels.

The editor distinguishes stable `$ref` usages from string alias usages. Delete warnings include both kinds.

The asset preview surface uses the PreviewManager thumbnail request path where possible. Asset kind determines what preview behavior can eventually be shown; not every asset kind has a rich preview yet.

## Editor Preview

Asset preview is represented by `AssetPreview`. It asks the preview manager for thumbnails and uses asset metadata such as dimensions, duration, kind, and content hash where available. The full Asset preview also hosts the read-only embedded metadata inspector; compact Asset cards continue to use the thumbnail contract and do not request embedded metadata.

Other component preview builders include asset metadata in their preview payloads so the engine preview can resolve image/font/script/material dependencies.

## Runtime Status

The native runtime `AssetManager` supports:

- mounting named asset sources;
- mounting directories;
- mounting indexed ZIP package sources;
- opening logical paths;
- reading binary and text data;
- checking existence and namespaces;
- describing mounts;
- typed loader bindings for fonts, textures, shader programs, materials, and audio;
- bounded native decoding of registered JSON-backed `data` Assets for Lua by stable Asset ID;
- asynchronous typed `request_*()` and speculative `prefetch_*()` entry points;
- owner-thread publication and lookup of residency-managed `AssetLease<T>` values;
- resource-alias resolution into typed requests.

Image preparation can retain one-bit source-alpha occupancy beside the shared texture lease when a
visual-alpha hotspot requires it, including every selected sprite Animation frame. The exact CPU charge is `ceil(width / 8) * height`; it is prepared
once per source texture generation, shared by every owner using that texture, and evicted with the
texture residency.

Custom hotspot highlighting uses a typed owner-derived binary `R8` mask request. Preparation
rasterizes the owner-union rectangles at source texel centers through the existing worker/cooperative
executor, request coalescing, prefetch, reservation, telemetry, owner-thread bgfx finalization,
mandatory publication, and eviction paths. Distinct owners may share one source texture while
retaining different masks. CPU hit testing remains analytic and does not read the generated mask.

Runtime logical paths are handled by `AssetPath` and `AssetSource` implementations. The authoring asset source path is not itself a runtime path until export/preview translates it.

Production consumers do not synchronously prepare typed resources. Mandatory world/material/Layout
and runtime-audio publication retains the required leases; missing leases remain loading failures or
cause rollback. ActiveText and editor-preview audio use asynchronous request handles. `MemoryAssetSource`
is retained for tests and explicit tooling fixtures, not for expanding production `.ntpkg` files.

Compiled image sampling is carried into typed texture requests and draw commands. Linear typed image
loads generate a complete RGBA8 mip chain when the image has more than one texel; nearest loads keep
only the base level. Material draws preserve the material's clamp/repeat address mode while using the
image asset's linear/nearest filter.

## Focused editor preview staging

Room, Layout, and Shader focused documents carry an explicit manifest containing only consumed
authoring Assets and compiled Shader outputs. The editor-facing entry separates the privileged
project-relative fetch path from the native logical `project:/` mount path. Every response is bounded
while streaming, checked against declared length when present, checked for exact bytes and SHA-256,
and written into a project-instance/generation namespace only after verification.

Logical links for a candidate generation publish as one rollback-capable transaction. Failure restores
the previous committed links; success removes resources omitted by the new manifest. Native apply
starts only after staging commits, and typed leases remain owned by the committed focused presenter.
Ordinary Assets and compiled Shader outputs keep distinct source kinds so authoring source paths are
never confused with generated runtime Shader paths.

Focused font entries retain both the authoring Asset ID used as the family alias and the staged
logical source path. The font cache key includes that direct path, and the text loader can register a
private runtime family from it without requiring separately published project font configuration.
This keeps focused Layout and Room fonts inside the same candidate/commit/rollback lease lifecycle as
textures, materials, and Shader programs.

## Export / Package Status

Authoring export maps semantic Asset kinds to runtime package entries appropriate for images, fonts, audio, video, text, data, and binary resources. Lua and shader source are packaged from their source-file inventories rather than through Asset-kind routing. Runtime packages can include all semantic project Assets or only Assets discovered from currently supported references; shader-source inclusion/stripping is handled separately by the shader/source packaging policy.

Alpha occupancy and custom hotspot masks are runtime-derived residency, not package files or
authoring assets. They are never exported, written to the filesystem, or retained in a
cross-generation content cache.

## Scripting Status

Registered JSON-backed `data` Assets are available to gameplay and Layout Lua through `Data.load(assetId)`. The call accepts only the stable Asset ID; authored Lua cannot supply a filesystem or logical Asset path. JSON is decoded natively and each successful load produces a fresh ordinary Lua value tree, so caller mutation cannot change the Asset or a later load. JSON `null` is preserved as the stable `Data.null` sentinel rather than collapsing object members or array positions to Lua `nil`.

Only JSON-backed `data` Assets are admitted by this API. It is not a general raw-JSON decoder/encoder and does not expose arbitrary text or filesystem reads. Layouts that depend on data should declare those Assets explicitly in their Layout dependencies so validation, focused preview, unused-Asset pruning, and runtime packaging retain the required files. Other Asset-backed runtime APIs, such as audio playback and material/image use, continue through their typed systems rather than through `Data.load`.

## Relationship To Other Entity Types

Assets are dependencies for:

- materials, when texture slots point to image Assets;
- layouts, for Asset-backed RML/RCSS and ordinary image/font/data dependency lists;
- characters, for pose and expression sprites;
- rooms, for backgrounds;
- scenes, for backgrounds/audio/etc. as scene support expands;
- package export, which copies semantic Asset files into runtime packages.

Shader stages and Lua modules use source-file paths and therefore do not create Asset dependencies merely because they contain source code.

## Legacy Reference Notes

Legacy reference files `AssetManager.hpp`, `AssetLoader.hpp`, `AssetManager.cpp`, and `AssetLoader.cpp` are useful for understanding old resource loading intent. They should not dictate new authoring asset serialization.

The new engine splits authoring asset records, package/export file entries, runtime logical paths, and typed loader bindings more explicitly than the old engine.

## Recommended Authoring Patterns

Use direct asset references for schema-owned dependencies that should participate in rename/delete safety. Use aliases for stable runtime-like resource names where a component expects a loose resource binding.

Keep imported files under kind-specific asset folders. Reimport rather than replacing IDs when the asset's logical identity should remain stable.

Use content hashes to drive preview thumbnail revisions and export cache invalidation where available.

## Current Implementation Files

Primary editor files:

```text
editor/src/shared/project-schema/authoring-assets.ts
editor/src/shared/project-schema/authoring-asset-references.ts
tools/project_authoring/semantic_graph.cpp
editor/src/renderer/project/asset-operations.ts
editor/src/renderer/editors/assets/AssetEditor.tsx
editor/src/renderer/editors/assets/AssetPreview.tsx
editor/src/renderer/editors/assets/asset-editor-utils.ts
editor/src/renderer/commands/builtin-commands.ts
tools/project_authoring/native_runtime_artifact.cpp
tools/project_authoring/native_runtime_physical.cpp
```

Primary engine files:

```text
engine/include/noveltea/assets/asset_manager.hpp
engine/include/noveltea/assets/asset_path.hpp
engine/include/noveltea/assets/asset_source.hpp
engine/include/noveltea/assets/resource_aliases.hpp
engine/include/noveltea/assets/typed_assets.hpp
engine/src/assets/asset_manager.cpp
engine/src/assets/resource_aliases.cpp
engine/src/render/bgfx/bgfx_typed_asset_loader.cpp
engine/src/text/text_asset_loader.cpp
engine/src/audio/audio_system.cpp
```

Useful legacy references:

```text
refs/NovelTea/include/NovelTea/AssetManager.hpp
refs/NovelTea/include/NovelTea/AssetLoader.hpp
refs/NovelTea/src/core/AssetManager.cpp
refs/NovelTea/src/core/AssetLoader.cpp
```

## Known Gaps

- Authoring asset records and runtime resource alias registries are related but not yet unified as one fully documented export/runtime resource model.
- Rich preview support varies by asset kind.
- Import/reimport file copying and thumbnail generation are editor-service concerns and should be documented further with the asset pipeline.
- Runtime resource aliases remain a lower-level registry rather than a unified authoring/runtime
  alias model.

The lower-level manifest is nevertheless strict: `resources/aliases.json` must use
`noveltea.resource-aliases` version 1, a wrapped `resources` object, and object-valued audio,
texture, and material entries. Unwrapped roots, string shorthand, alternate field names, and
noncanonical enum casing are rejected as unsupported shapes.

## Future Work

- Stabilize alias export semantics for textures, audio, materials, and layout dependencies.
- Expand preview generation for fonts, audio, text, shaders, and binary/data assets.
- Document exact package manifest entries once package format stabilizes.
- Add migration notes for importing legacy projects into new asset records when that importer is intentionally scoped.

## Verification

This doc is reconciled with the current asset schema, export/package pipeline, asynchronous runtime
request/residency API, lease-only prepared-resource consumers, and permanent source-policy test.
