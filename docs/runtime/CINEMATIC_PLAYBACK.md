# Synchronized Cinematic Video Playback

This document defines the media preparation, A/V synchronization, presentation lifetime, checkpoint,
and failure-recovery contract for synchronized cinematic video playback introduced in `#886`.

## Prepared Media Contract (`prepared-media` v1)

Prepared Video pictures remain video-only (`assets/.prepared-media/<sha256>/opaque.webm` plus
optional `alpha.webp`) so Stage visuals, silent Animation motions, and cinematic playback share one
verified picture encode for the same Video Asset source.

- **Separate cinematic audio artifact:** When a Video Asset is referenced by a cinematic use (a
  Scene `play-video` Event or a Lua-referenced cinematic Video Asset marked `cinematic: true` in the
  compiled project) and its source contains an audio stream, native media preparation extracts a
  deterministic 48 kHz stereo FLAC artifact under its own content-addressed path
  (`assets/.prepared-media/<sha256>/audio.flac`) and records optional
  `cinematicAudio: { contentHash, path, durationMs }` on the `videos[]` entry in
  `assets/.prepared-media/manifest.json`.
- **Silent-use exclusion:** Video Assets referenced only by silent Stage visuals, Animation
  motions, or external-audio-only `play-video` instructions never extract or ship `cinematicAudio`.
  Package assembly rejects `cinematicAudio` on those Video Assets with
  `runtime_package.unexpected_cinematic_audio`.
- **Silent cinematic sources:** A cinematic Video Asset whose source has no audio track prepares its
  video-only picture with `cinematicAudio` omitted and plays cleanly on the gameplay clock.
- **Localization:** Localized Video Asset variants resolve both their localized picture entry and
  their localized `cinematicAudio` entry per supported locale. When a cinematic selects
  `audioSource: "external"` with an `audioAsset`, the Audio Asset resolves independently through
  `CompiledProject::resolve_audio_asset` (`voice_locale` → `text_locale` → `parent_locale` →
  `source_locale`), so audio-only dub changes reuse the exact same prepared `opaque.webm` picture
  with zero video re-encodes.

## A/V Synchronization Contract (`CinematicPlaybackController`)

Synchronization is owned by backend-neutral `noveltea::core::CinematicPlaybackController`
(`engine/include/noveltea/core/cinematic_playback.hpp`) and realized by
`noveltea::CinematicVideoPlaybackHost` (`engine/include/noveltea/cinematic_video_host.hpp`).

### Master Clock Selection

- **Audio master clock:** Active while the cinematic has audio, is unmuted, plays at `1.0×` speed,
  the audio voice is active and reporting a valid position (`AudioBackend::voice_position_ms()`),
  gameplay is not paused, and audio output is not suspended.
- **Gameplay fallback clock:** Used when the source is silent, muted, playing outside `1.0×` speed,
  or after a shorter audio stream finishes before the picture timeline reaches `duration_ms`.

### Drift Correction Policy

- **Deadband (`<= 15 ms`, `kDriftDeadbandMs`):** Small jitter is absorbed monotonically without
  stepping the visual playhead backward.
- **Soft slew (`(15 ms, 80 ms]`):** Moderate positive drift slews smoothly toward the audio cursor
  without abrupt frame jumps.
- **Hard resync (`> 80 ms`, `kDriftResyncThresholdMs`):** Large forward drift snaps forward to the
  audio cursor; large backward audio lag never rewinds the visual playhead and instead issues an
  audio seek to the live visual playhead.

### Speed Changes, Mute Toggles, Gameplay Pause, and Seek

- **Outside `1.0×` speed:** Cinematic audio is muted and paused to avoid pitch distortion, and the
  visual playhead advances smoothly on the gameplay clock scaled by `speed`. Returning to `1.0×`
  issues a track seek to the live visual playhead, holds gameplay progression cleanly until the seek
  settles, and resumes audio-master tracking without a playhead jump.
- **Mute toggle:** Muting transitions to the gameplay clock without moving the playhead; unmuting
  seeks the audio voice to the live visual playhead and returns to audio-master tracking once
  settled.
- **Gameplay pause:** Pauses both picture progression and the cinematic audio voice together;
  resuming continues both from the exact paused timestamp.
- **Markers:** Marker crossings are emitted monotonically in forward order without duplicates across
  pause, mute toggles, speed changes, and drift correction. Seeking forward suppresses skipped
  markers while allowing markers ahead of the new playhead to fire on later forward play.

### Web Autoplay Unlock Recovery

- On Web (`__EMSCRIPTEN__`), `AudioBackend::audio_output_suspended()` detects a suspended WebAudio
  `AudioContext`.
- While output is suspended for an audible `1.0×` cinematic, `CinematicPlaybackController` reports
  `autoplay_blocked = true`, keeps the audio voice paused, and holds the visual playhead at its
  current frame.
- On the next user gesture (`Engine::handle_event`), `AudioSystem::try_resume_audio_output()`
  resumes the `AudioContext`, unlocking picture and audio together. Silent or muted cinematics are
  unaffected.

## Authoring, Runtime, and Checkpoint Behavior

- **Scene Event (`play-video`):** Defaults to `owner: "invocation"`, `waitForCompletion: true`,
  `audioSource: "embedded"`, `audioAsset: null`, `volume: 1`, `muted: false`,
  `backgroundAudioMix: "pause"`, `fit: "fit"`, `targetRect: null`, `background: "#000000"`
  (opaque black letterbox bars), `skipPolicy: "always"`, and `allowPlayerControls: true`. Plays
  once over the Stage (below Shell/Pause UI). When `audioSource: "external"`, `audioAsset` is
  required and must reference an `audio` Asset; when `audioSource: "embedded"`, `audioAsset` must
  be omitted/null.
- **Framing & background (`#887`):**
  - `fit`: `"fit"` (default aspect-preserving contain with letterboxing/pillarboxing), `"fill"`
    (aspect-preserving cover with centered UV crop), or `"stretch"` (fill target rectangle ignoring
    source aspect ratio).
  - `targetRect`: optional normalized screen rectangle `{ x, y, width, height }` inside `[0, 1]²`
    with positive `width`/`height` and `x + width <= 1`, `y + height <= 1` (`null` means fullscreen
    `{ 0, 0, 1, 1 }`).
  - `background`: `#RRGGBB` or `#RRGGBBAA` hex color drawn behind the cinematic frame, or `null`
    (transparent over existing Stage content).
- **Skipping, viewing history, and player controls (`#887`):**
  - `skipPolicy`: `"always"` (default), `"after-viewed"` (permitted only when the active
    `Player Profile` has completed the logical Video Asset naturally), or `"never"`.
  - **Viewing-history key (`player-profile-state` v1):** Recorded as
    `SeenVideoAsset { asset_id }` (`{ "kind": "video-asset", "assetId": "<logical-id>" }`) on the
    logical Video Asset ID so locale variants share viewing history within the active
    `Player Profile` while keeping distinct profiles isolated.
  - **Recording trigger:** Credited strictly on natural completion of a blocking cinematic
    playback (`PlaybackWaitOutcomeKind::Completed`). Skipped, failed, or owner-cancelled playbacks
    do **not** mark the clip as viewed.
  - **Deliberate skip input:** Fresh, non-repeat `Space`, `Enter`, or `Keypad Enter` while a
    cinematic is active, or a fresh primary left mouse button / touch press routed through
    `HostInputRouter` (`FastForwardPresentationToolingAction`). Key repeats, passive mouse motion,
    wheel events, and releases never skip. `Escape` / `SystemBack` continues to route to the shell
    pause menu.
  - **Exclusion from player controls (`allowPlayerControls: false`):** Excludes player-initiated
    cinematic controls — skip, transport pause/resume, mute toggle, and subtitle toggle — while
    preserving global shell/escape pause and authoritative runtime/Lua controls.
  - **Skip completion & distinct outcome:** A permitted skip completes the Event normally, stops
    synchronized video/audio immediately, restores underlying Stage presentation and prior
    Music/Ambience playback and levels, and preserves distinct skip information
    (`PlaybackWaitOutcomeKind::Skipped` / `PlayVideoOutcomeKind::Skipped`, and Lua outcome
    `"skipped"`).
- **Background Audio Mixing (`Pause` / `Duck` / `Continue`):**
  - Managed per `PresentationOperationId` in `RuntimeAudioAdapter`, composing across concurrent
    cinematics with precedence **`Pause > Duck > Continue`**.
  - `Pause` (default) pauses existing Music and Ambience tracks for the duration of playback.
  - `Duck` leaves Music and Ambience playing while linearly attenuating them over
    `kCinematicDuckAttackMs` (`80 ms`) to `kCinematicDuckMusicGain` (`0.25`) and
    `kCinematicDuckAmbienceGain` (`0.35`), releasing linearly over `kCinematicDuckReleaseMs`
    (`350 ms`) once no `Duck` hold remains. If a `Pause` hold ends while a `Duck` hold is still
    active, background tracks unpause directly at the ducked level without spiking to `1.0`.
  - `Continue` leaves Music and Ambience untouched.
  - Completion, cancellation, owner teardown, and playback failure remove only that operation's hold
    and restore prior playback and levels; `reset()` clears all holds and snaps the duck envelope
    immediately back to `1.0`.
- **Lua API:** `noveltea.presentation.play_video(asset, options)` (defaults `wait = true`,
  `owner = "scene"`, `audio_source = "embedded"`, `volume = 1.0`, `muted = false`,
  `background_audio_mix = "pause"`, `fit = "fit"`, `target_rect = nil`, `background = "#000000"`,
  `skip_policy = "always"`, `allow_player_controls = true`) and
  `noveltea.presentation.play_video_and_wait(asset, options)` return `(ok, err, outcome)` where
  `outcome` is `"completed"`, `"skipped"`, `"stopped"`, `"replaced"`, `"cancelled"`, `"failed"`, or
  `"started"` (when `wait = false`). In Lua, pass `background = false` or
  `background = "transparent"` for transparent compositing over existing Stage content. Runtime
  adjustments use `noveltea.presentation.set_video_volume(volume, video?)` and
  `noveltea.presentation.set_video_muted(muted, video?)`.
- **Owner lifetime & audio restoration:** Ending the owning Scene Invocation cancels active
  cinematic playback immediately and restores underlying Stage presentation and prior Music and
  Ambience playback/levels. Completion and playback failure restore them identically.
- **Deferred Save & Checkpoints:** Blocking `PlayVideoOperation` holds
  `CheckpointClass::CausalBarrier`, deferring save requests through blocking playback until the
  next `Checkpoint Boundary`. Restoring the preceding checkpoint starts the movie again cleanly.
- **Failure recovery:** Missing prepared media, mandatory asset load failures, video decode errors,
  or audio start failures surface a `Warning` diagnostic and resolve the awaiting Scene or Lua
  caller safely without stranding Flow or faulting the `RuntimeSession`.

## Subtitles (`#889`)

- **Authoring & Import:** `.srt` and `.vtt` files import as `kind: 'text'` Assets. Video Assets
  associate localized tracks via optional `videoSubtitles: [{ locale, asset }]` (unique per locale,
  exported on `compiled-project` v1 as `resources.assets[].subtitles`).
- **Validation & Sanitization:** `noveltea::core::parse_subtitle_track`
  (`engine/include/noveltea/core/subtitles.hpp`) enforces strict UTF-8 encoding (rejecting UTF-16/32
  BOMs, NUL bytes, and invalid sequences), a `2 MiB` file cap (`kMaxSubtitleFileBytes`), a `16,384`
  cue cap (`kMaxSubtitleCues`), valid SRT/WebVTT timestamps with `end_ms > start_ms`, and markup
  sanitization before `ActiveText` (escaping literal `[`/`]`, converting `<b>`/`<i>`/`<u>`/`<s>`
  to BBCode, dropping `<script>`/`<style>` blocks, and stripping unsupported tags with warnings).
- **Prepared Media & Picture Reuse:** Cinematic videos store canonical prepared cues under
  `assets/.prepared-media/<sha256>/subtitles.json` referenced by `cinematicSubtitles[]` in
  `prepared-media` v1. Subtitle content is excluded from the picture/audio hashes so subtitle-only
  edits reuse `opaque.webm`, `alpha.webp`, and `audio.flac`. Silent-only Video Assets reject
  unexpected `cinematicSubtitles`.
- **Independent Locale Fallback:** Runtime resolves subtitle tracks through the Project locale
  fallback chain (`locale -> parentLocale -> sourceLocale`) independently of picture and audio
  variants.
- **Player Preferences & Rendering:** `runtime-user-settings` v1 stores
  `subtitles: { enabled, scale, backgroundOpacity, outline }` (`scale` in `[0.5, 2.5]`,
  `backgroundOpacity` in `[0, 1]`). `CinematicVideoPlaybackHost` evaluates active cues on the
  half-open interval `[start_ms, end_ms)` directly from the synchronized `CinematicPlaybackController`
  playhead, freezing through pause, clearing immediately on completion/skip/cancel/teardown, and
  rendering through NovelTea's `ActiveText` pipeline (`build_active_text_layout` /
  `Renderer::draw_active_text`).
