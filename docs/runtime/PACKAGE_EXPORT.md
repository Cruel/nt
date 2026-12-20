# Runtime Package Export

Hotspot package ownership and runtime-derived mask behavior are specified in
`docs/architecture/HOTSPOT_AUTHORING_INTERACTION_AND_RUNTIME.md`.

A Runtime Package that uses an optional compiled feature lists it in
`manifest.json` under `required_features`. The compiler derives `spatial-3d`
from Stage and Composition definitions, including nested members. Packages with
no optional requirements omit the field. Player bootstrap checks the build's
feature support, and the runtime compares the manifest with the gameplay
definition before admitting a package. Platform export uses the template's
`compiledFeatures`; these requirements are separate from OS capabilities.

A reachable Model attachment adds `model-3d` and `spatial-3d`. Native, Web and
Android templates advertise Model support when built with `NOVELTEA_ENABLE_MODEL_3D`
(enabled by default). An unused Model Asset alone does not require this feature.

### Prepared Model files

Focused preview, Play and package export use the same pinned source revisions.
The compiled Model path is `assets/.prepared-models/<asset-id>/model.ntpm`.
NTPM V1 (current NVR2 humanoid layout) contains geometry, hierarchy (including exact signed glTF rest TRS where authored),
materials, image metadata, skins and normalized joint influences, sparse morph targets and
joint-local rest/delta envelopes. A required trailing clip count precedes length-prefixed clip
sections, each with an MRN node-addressed scalar morph-track section and optional Ozz TRS payload. OZ2 clips additionally map bounded auxiliary Ozz vector correction tracks to authored translation/scale channels; OZ1 clips need no corrections. Static Models write zero.
A required layout discriminator rejects earlier development
artifacts, which must be regenerated rather than migrated.
Compiled Model attachments preserve sparse authored TRS channels and their blend, rather than
baking an override into a rest-relative matrix. They carry an Asset-wide
`ozzClipCount` and a `structureHash` over bindings, scenes, rest hierarchy and clip curves.
Both fields participate in the existing Stage and Composition Save Contract projection.
Any declared attachment whose playback catalogue contains a TRS channel requires `model-3d-ozz`, even if the Stage is
unmounted or the occurrence excludes every clip. A template must provide all three features
including `model-3d` and `spatial-3d`. Following [Ozz admission](../architecture/CXX_RUNTIME_DEPENDENCY_POLICY.md#ozz-first-link-admission-780),
native preparation and player templates enable Ozz by default with Model support. Static-only
builds explicitly disable Ozz; their templates do not advertise `model-3d-ozz`, and preparation
without the native Ozz converter rejects TRS-animated Models but can prepare morph-only clips.
Morph playback addresses node/target pairs. Nodes sharing immutable mesh geometry
retain independent default weights and animation curves. Logical named and mesh-pinned
bindings fan out across selected matching nodes; node-pinned bindings address only that node.
Model spawn catalogs include node-to-mesh membership so Character Profiles and Stage Controllers
selecting roots retain only morph channels and binding targets on included nodes.
Encoded raster bytes live separately as `image-<index>.png` or `image-<index>.jpg`
in that directory. The package inventory includes those files and excludes the raw
glTF container and mesh dependencies. A linked Image Asset retains its ordinary path.
The host publishes verified files by SHA-256 under `.noveltea/build/prepared-models/`.
These physical cache paths are private to the host. Changed sources, dependency sets
or corrupted cache entries fail preparation. Rebuild from admitted sources after
discarding invalid cache entries. Players reject unsupported NTPM versions.

For the static Model witness, use a clean build or set
`NOVELTEA_NATIVE_CLI_BUILD_IDENTITY` to the exact local build identity at configure
time. Build the Linux targets `noveltea-focused-preparation-certify` and
`noveltea-player`. The former stages the private worker shaders for the render test.
Run `ctest --test-dir build/linux-debug --output-on-failure --no-tests=error -R '^native_cli_model_(staging|render_boot)$'`.
To exercise the WASM widget, build `noveltea-editor-preview` with the
`web-editor-preview` preset and repeat the staging test with
`NOVELTEA_MODEL_WASM_ROOT=$PWD/build/web-editor-preview/apps/editor_preview`.
The boot test removes the source Project before launching the player.

## Final Package Contract

Runtime exports are ZIP-based `.ntpkg` files with safe relative paths. The authoritative documents
are separate:

- `game`: canonical `noveltea.compiled.project` format version 1.
- `manifest.json`: Runtime Package Format V1 with package identity, canonical reference
  resolution, world raster policy, accessibility policies, platform launch data, inventory, sizes, and
  optional checksums.
- `shader-materials.json`: optional shader/material manifest.
- referenced assets and required compiled shader binaries.
- `licenses/index.json` and separate Project-authored `.txt`/`.md` notices beneath
  `licenses/<Project-relative-path>`; no engine/player-template notices belong in `.ntpkg`.

Project Settings `distributionNotices` are unconditional references to Project files. Asset
attachments whose purpose is `distribution-notice` contribute only if that physical Asset appears
in the final, pruned and localized export file inventory. Shared Project paths are packaged once;
distinct paths remain distinct even if their basenames or contents match. Conflicting explicit
display names for the same Project path block export. The index sorts entries by Project path and
records the source path, display name, and original-byte SHA-256. Notices remain outside the
Compiled Project's gameplay Asset registry and are displayed as literal plain text.

Only safe Project-contained `.txt`/`.md` files containing valid UTF-8 with no forbidden controls
and at most 1 MiB are accepted. Prepared Runtime Artifacts pin the original SHA-256 of each
applicable notice; verification rechecks those revisions independently of saved Project JSON, and
the native writer rejects a change between preparation and package writing. Source files are
stored byte-for-byte, without whitespace, BOM, or newline normalization. The loader verifies the
notice index and its declared physical files alongside the general package inventory and checksums.

Opaque video-backed Animation may additionally contribute private prepared-media entries beneath
`assets/.prepared-media/`, including private semantic frame metadata and a prepared opaque
VP9/WebM representation. These entries are runtime-artifact implementation data, not authored Animation
semantics or a frozen public package-media schema. Gameplay JSON continues to reference only the
semantic Video Asset/motion contract.

Gameplay JSON never embeds package inventory or shader/material manifests. The derived `shader-materials.json` uses only the current canonical runtime shape: Material pipeline blend state is taken from the certified role contract, renderer-owned samplers are supplied by the renderer, and retired authored fields/source aliases are rejected rather than preserved for compatibility.

## Production

The editor and CLI call the host-neutral `prepareRuntimeArtifact` module, which wraps the single
`publishCompiledArtifact` compiler publication module. Preparation adds file entries,
shader/material metadata, required shader binaries, package options, diagnostics, and source
identity without rebuilding gameplay properties. Only its `prepared` outcome carries an immutable
Prepared Runtime Artifact; `blocked` and `cancelled` cannot be passed to package writing.

Preview, playback, package export, and platform export consume the exact canonical gameplay bytes
from publication. Runtime-package-classified compiler/readiness errors block publication and export;
platform-only deployment errors do not block Play or `.ntpkg`.

Blank or malformed authored project name/version values remain visible authoring diagnostics, while
detached runtime output deterministically uses `[Unnamed Project]` and `0.0.0`. Those fallbacks never
rewrite authoring content or recovery metadata.

The native `ProjectPackageWriter` accepts the compiled gameplay JSON plus package options. It has no
`ProjectDocument` overload and no old-format writer.

Each package file entry carries an explicit storage policy: `auto`, `stored`, or `compressed`.
`auto` still avoids redundant ZIP deflation for media that already has its own compression, but
runtime seekability never depends on filename conventions. The editor marks authored audio entries
`stored` and lists them as required-seekable package paths because music, ambience, or voice playback
may stream an asset regardless of its directory or extension. The native writer validates the final
entry inventory and rejects any required-seekable path that is missing or ZIP-compressed. Consequently
paths such as `assets/audio/theme.wav`, FLAC, and M4A remain directly seekable when runtime semantics
select streaming.

For Animation video, export resolves every motion against the selected locales, including inherited
variants and source fallback. A translated-only selection can omit the base picture. Multiple locales
using the same physical Asset share its catalog entry. The authoring Project keeps the originals,
and warm exports verify their revisions separately from the package inventory. Play and package
loading reject missing or unselected representations, orphan picture or mask files, and original
video payloads. Run `node scripts/check-localized-video-package.mjs` with the built CLI, pinned
FFmpeg and Feature Lab models to decode the localized archive fixtures. The #879 check produced
a red source (90 samples, 3000 ms) for missing Japanese mappings and a cyan picture with a
transparent left half (45 samples, 1500 ms) for French and inherited Canadian French. Each WebM
had one video stream and no audio. The single-locale exports contained only the selected picture
and its mask when applicable.

Video preparation generates private
semantic frame metadata and opaque VP9/WebM through the pinned authoring FFmpeg. Embedded audio is
omitted and yields an authoring warning because generic Animation is visual-only. Native players use
libwebm plus persistent hardware-preferred/libvpx fallback decoding of that same prepared WebM;
browser preview retains browser decoding. The prepared-media package deduplicates identical encodes
under `assets/.prepared-media/<contentHash>/opaque.webm` (and decoupled
`assets/.prepared-media/<alphaContentHash>/alpha.webp`) and emits physical-asset-keyed `videos[]`
entries with encoded dimensions and `samples[]` durations in
`assets/.prepared-media/manifest.json`, without intermediate PNGs or a raster fallback. Trimming,
`frameSampling`, and logical canvas aspect-fit mapping happen at runtime rather than per-motion
encoding.
Native YUV upload/conversion and sample residency use the existing typed transactions and
asynchronous requests; see `docs/assets/NATIVE_VIDEO.md`. Ordinary publication and causal finite named-motion startup require only the selected
initial sample (including the operation's initial marker) and Material closure, not every video
sample. The mandatory transaction remains failure-atomic for those startup resources. Later samples
stream on demand; a late final sample delays finite completion until realized, and terminal sample
failure fails the running operation through the typed presentation diagnostic path. The native media
stream requests frames at NovelTea-owned presentation times, with bounded current/pending decode
interest and explicit hidden-occurrence cancellation. This representation is intentionally
replaceable by later target-specific media encodings without changing authored or compiled Animation
meaning.

## Loading and Validation

The engine package loader rejects:

- unsafe, duplicate, missing, or unmanifested archive entries;
- unsupported manifest/gameplay schema or version;
- mismatched project identity;
- checksum or declared-size mismatches;
- malformed shader/material metadata or absent required shader binaries;
- malformed, missing, duplicate, or semantically mismatched private prepared-video metadata/frames;
- invalid compiled references/resources;
- Lua that fails certification.
- missing, unindexed, renamed, altered, or invalid distribution notices.

No legacy package reader or fallback exists. A package is assembled into
`LoadedCompiledPackage` only after all validation succeeds.

`ZipAssetSource` supports either a package path or immutable package bytes. Path-backed construction
opens the archive once, retains that file identity, and indexes the central directory without
materializing the complete archive. Independent entry readers use synchronized read-at access to the
retained file plus private decompression cursors. Atomically replacing the pathname therefore affects
only a newly mounted source generation; existing leases and reader factories continue reading the
original archive. Stored entries report direct seekability and read from their package range;
deflated entries report non-seekability and use independent streaming decompression state.
Archive indexing rejects unsafe or duplicate paths, supports ZIP64 metadata, and preserves typed source
error codes and package/entry context. Music and ambience validation rejects any classified entry that
is not directly seekable.

Audio residency captures the selected mounted source and logical path in an `AssetReaderFactory`.
Miniaudio's custom VFS maps its private resource name to that factory, opening a fresh independent
`AssetReader` for each long-form data source. Package-backed music and ambience therefore read and
seek directly inside the stored ZIP entry, retain no whole-entry encoded `AssetBlob`, and remain bound
to the source generation from which they were prepared even if the namespace is later replaced.
Miniaudio owns two one-second decoded stream pages at the configured 48 kHz stereo float format;
NovelTea charges 768,000 audio bytes per resident stream source and pins the resident asset for the
lifetime of playback.

Native and materialized Android package startup opens the `.ntpkg` through `AssetManager`, mounts a
path-backed `ZipAssetSource` as the `project:/` namespace, and reads `manifest.json`, `game`, the
optional manifest-declared `shader-materials.json`, plus detached `localization/<locale>.json`
catalogs one at a time when present. Detached catalogs are strictly decoded and validated against the
Source Message contract, then released; startup retains only Source plus the negotiated startup
locale catalog. Other payloads are validated from indexed inventory and central-directory CRC
metadata without eager decompression. Later locale changes reopen only the requested detached catalog,
prepare it before semantic commit, and collapse residency back to Source plus active locale after the
transaction succeeds. After decoding, generic JSON documents are released and `RunningGame` retains
only the typed compiled project/package model and the bounded active localization working set.

Typed asynchronous preparation is the only production prepared-resource path for visual, font-source,
and audio assets. Preparation tasks may checkpoint after parsing metadata and request an atomic
owner-thread expansion of their temporary-memory reservation before any larger allocation. A
mandatory expansion defers behind concurrent temporary work or is admitted serially with pressure
telemetry when one asset alone exceeds the budget; an oversized prefetch is rejected before decode.
Mandatory runtime publication retains the leases needed by world rendering, mounted
Layouts, material/shader binding, and desired audio. Missing leases keep publication pending or fail
and roll back with structured diagnostics; no synchronous prepared-resource compatibility method is
available. ActiveText owns a generation-aware asynchronous font request and reacquires it after
compiled-project font configuration changes; editor preview audio issues asynchronous Demand requests
before playback. The engine neither extracts a package into a
whole-package `MemoryAssetSource` nor materializes long-form audio as a whole-entry blob.

Web startup owns the full package download in the browser and reports one loading operation across
`DownloadingPackage`, `VerifyingPackage`, `OpeningPackageIndex`, and `LoadingStartupContent`.
Package-download progress uses response bytes when `Content-Length` is available and remains
indeterminate otherwise. Navigation cancels the active operation, retryable transport failures expose
retry with a new operation ID, and checksum/config/package failures remain fatal.

The browser verifies the configured SHA-256 before releasing Emscripten's run dependency. At runtime
initialization it copies the completed bytes directly into the final C++-owned immutable archive
allocation, clears the JavaScript reference immediately, and constructs a memory-backed
`ZipAssetSource`; the package is never written to Emscripten's virtual filesystem. The startup loader
reads package metadata, minimum startup entries, and any detached locale catalogs sequentially for
validation without retaining the complete multilingual catalog set; later consumers reopen other
entries on demand through the mounted ZIP source. After handoff, Web retains one compressed package
backing plus the active decompressed working set rather than a VFS package copy or all decompressed
entries/catalogs.

Both threaded and explicit no-thread Web profiles use this same archive handoff and ZIP-entry access
path. `NOVELTEA_ENABLE_THREADS` selects SDL-worker versus cooperative NovelTea job execution;
`NOVELTEA_WEB_THREADS` is not a supported option or compatibility symbol.

## Player Export

Platform staging writes Player Runtime API V1 configuration alongside the runtime package, whose
manifest carries the same Player Runtime API V1 compatibility value,
template files, and
platform-specific launch metadata. The player verifies config format, package API, checksum, and
capabilities before calling the shared compiled-project loader.

`player.json` carries reference resolution, world raster policy, accessibility policies, and the
fully resolved asset-memory policy selected by the platform export profile. That policy contains the
preset name, prepared-CPU/GPU/audio/temporary byte ceilings plus independent prepared-CPU/GPU/audio
Warm byte ceilings; it never carries a percentage-only Warm limit or uses an omitted value to mean
unlimited. Version-2 configs produced before this field existed
remain valid and resolve to the target's measured Balanced defaults. Desktop, Web, and Android staging
derive launch aspect/orientation from reference resolution at their platform boundary; those derived
values are not duplicated into the compiled project or canonical package display metadata. See
`docs/assets/ASSET_MEMORY_PROFILES.md` for measurements and exact defaults.

Authoring may select either a built-in policy or a reusable named Project policy. Named definitions
are resolved during platform orchestration from their built-in base plus absolute overrides. Only the
resolved target/preset marker and concrete limits are serialized to player/deployment metadata; the
Project policy ID and inheritance structure are tooling-only configuration.

The renderer prepares one current-revision Prepared Runtime Artifact. Main-process orchestration
strictly parses its current schema, verifies profile, source identity, gameplay bytes, and package
inventory, hashes the produced package, and requires matching package evidence before staging. A
stale renderer result or mismatched package bytes cannot bypass readiness.

## Verification

Relevant coverage includes deterministic compiler publication, gameplay-byte equivalence across
consumers, shader/package inventory and storage-policy tests, ZIP path-safety/ZIP64/corruption and
concurrent-reader tests, malformed package/schema tests, player bootstrap tests, Desktop/Web/Android
staging matrices, current-revision evidence checks, packaged-editor smoke, and Linux/Web/Android
builds. Production paths remain free of whole-package materialization, Web VFS package copies,
synchronous prepared facades, and raw/path-based audio playback.
