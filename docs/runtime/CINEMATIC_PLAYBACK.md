# Synchronized Cinematic Video Playback

This document defines the media preparation, A/V synchronization, presentation lifetime, checkpoint,
and failure-recovery contract for synchronized cinematic video playback introduced in `#886`.

## Prepared Media Contract (`prepared-media` v1)

Prepared Video pictures remain video-only (`assets/.prepared-media/<sha256>/opaque.webm` plus
optional `alpha.webp`) so Stage visuals, silent Animation motions, and cinematic playback share one
verified picture encode for the same Video Asset source.

- **Separate cinematic audio artifact:** When a Video Asset is referenced by a cinematic use (a
  Scene `play-video` Event or a Lua-referenced cinematic Video Asset marked `cinematic: true` in the
  compiled project) or by a Stage video with
  [`visual.audio`](AUDIO_PLAYBACK.md#stage-video-audio) (`stageVideoAudio: true`), and its source contains an audio stream, native media preparation extracts a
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
- **Audible Stage videos without a track:** preparation writes `cinematicAudio: null`. An audible Stage
  video that has neither a soundtrack nor this marker fails assembly with
  `runtime_package.missing_video_soundtrack`.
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

### Speed Changes, Mute Toggles, Gameplay Pause, Seek, Range, and Looping (`#890`)

- **Independent transport (`play`, `pause`, `resume`, `stop`, `restart`):** Pauses and resumes both
  picture progression and the cinematic audio voice together. `stop` resets to the start of the
  active clip range (`clip_position_ms = 0`), pauses audio, releases background audio mix holds,
  and settles active waits with `stopped` while keeping the cinematic handle available for
  `play()` or `restart()` until owner teardown or completion.
- **Clip-relative range & frame addressing:** `set_range(start_ms, end_ms)` trims playback to
  `[start_ms, end_ms]` inside the source duration, resets to clip-relative `0 ms`, and exposes
  clip-relative `position_ms`, `duration_ms`, and markers (markers outside the active range are
  hidden from status and wait resolution). `seek_frame(frame)` addresses zero-based frames within
  the active clip range when prepared frame count is available.
- **Looping:** `set_loop(enabled)` wraps seamlessly at the end of the active clip range without
  completing the cinematic, increments `loop_count`, seeks the synchronized audio voice back to the
  loop start, and resets per-iteration marker state so markers fire once per iteration. Audio
  shorter than the picture stays silent until the wrap returns to a position it covers.
- **Speed bounds (`(0, 64]`):** Positive finite speeds up to `64×` are accepted; non-positive,
  non-finite, or `> 64×` values are rejected without mutating state. Outside `1.0×` speed,
  cinematic audio is muted and paused to avoid pitch distortion, and the visual playhead advances
  smoothly on the gameplay clock scaled by `speed`. Returning to `1.0×` issues a track seek to the
  live visual playhead, holds gameplay progression cleanly until the seek settles, and resumes
  audio-master tracking without a playhead jump.
- **Mute toggle:** Muting transitions to the gameplay clock without moving the playhead; unmuting
  seeks the audio voice to the live visual playhead and returns to audio-master tracking once
  settled.
- **Gameplay pause:** Pauses both picture progression and the cinematic audio voice together;
  resuming continues both from the exact paused timestamp.
- **Markers & timed content:** Marker crossings are emitted monotonically in forward order without
  duplicates across pause, mute toggles, speed changes, and drift correction. Seeking, frame
  seeking, marker seeking, and range changes reposition picture, audio, and active subtitle cues
  synchronously without replaying skipped marker callbacks.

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
  (opaque black letterbox bars), `skipPolicy: "always"`, `allowPlayerControls: true`, and
  `order: 0`. Plays once over the Stage (below Shell/Pause UI). When `audioSource: "external"`, `audioAsset` is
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
    cinematic [claims the skip](#skip-routing), or a fresh primary left mouse button / touch press routed through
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
- **Scene Event (`video-playback`, `#890`):** Targets an earlier enabled `play-video` Event in the
  same Scene by exact `eventId` and applies transport (`play`, `pause`, `resume`, `stop`,
  `restart`, `cancel-waits`), clip-relative time (`seek`), frame (`seek-frame`), marker
  (`seek-marker`), speed (`set-speed` in `(0, 64]`), loop (`set-loop`), range (`set-range`), or
  audio (`set-volume`, `set-muted`) controls, with an optional `wait` (`completion`, `loop`,
  `position`, or `marker`). A later `wait` Event with `waitKind: "playback"` and
  `target.kind: "video-event"` can also wait on `completion`, `loop` (when looping may be enabled
  by an earlier `video-playback` or `run-lua` Event), `position`, or `marker`.
- **Lua API (`#886`, `#887`, `#890`):**
  - `noveltea.presentation.play_video(asset, options)` (defaults `wait = true`, `owner = "scene"`,
    `audio_source = "embedded"`, `volume = 1.0`, `muted = false`, `background_audio_mix = "pause"`,
    `fit = "fit"`, `target_rect = nil`, `background = "#000000"`, `skip_policy = "always"`,
    `allow_player_controls = true`, `order = 0`) and
    `noveltea.presentation.play_video_and_wait(asset, options)` return `(ok, err, outcome)` for blocking calls, or `(ok, err, "started", handle)` for
    non-blocking `play_video(asset, { wait = false })`, where `outcome` is `"completed"`,
    `"skipped"`, `"stopped"`, `"replaced"`, `"cancelled"`, `"failed"`, or `"started"`. In Lua, pass
    `background = false` or `background = "transparent"` for transparent compositing over existing
    Stage content.
  - `noveltea.presentation.video_playback(options?)` resolves an active cinematic `VideoPlaybackHandle`
    by exact invocation identity (optionally filtered by `event`, `video`, `owner`, `room`). Handles
    expose `:status()`, `:play(wait?)`, `:pause()`, `:resume()`, `:restart()`, `:stop()`,
    `:seek(time_ms)`, `:seek_frame(frame)`, `:seek_marker(marker)`, `:set_speed(speed)`,
    `:set_loop(loop)`, `:set_range(start_ms, end_ms)`, `:set_volume(volume)`, `:set_muted(muted)`,
    `:cancel_waits()`, `:wait_for_completion(opts?)`, `:wait_for_loop(opts?)`,
    `:wait_for_position(time_ms, opts?)`, `:wait_for_marker(marker, opts?)`,
    `:on(event, callback, opts?)`, and `:off(id)`. Stale handles from completed, cancelled, or
    replaced cinematics fail explicitly.
  - Invalid-wait protection mirrors Stage playback: enabling loop while a completion wait or
    blocking `play_video` caller is active, disabling loop while a loop wait is active, or narrowing
    range past an active position/marker wait fails with `playback.wait_conflict` until
    `:cancel_waits()` or `:stop()` releases those waits.
  - Control from other active owners (such as a detached Scene or callback) while an initiating
    caller is blocked in `play_video` detaches blocking Flow completion on `:cancel_waits()`
    (`"cancelled"`) or `:stop()` (`"stopped"`) via a single queued settlement so the waiting caller
    resumes **exactly once**, while compatible controls (`pause`, `resume`, `seek`, `set_speed`,
    `set_volume`, `set_muted`, etc.) keep the caller waiting until natural or interrupted
    settlement.
  - Convenience shims `noveltea.presentation.set_video_volume(volume, video?)` and
    `noveltea.presentation.set_video_muted(muted, video?)` remain available for quick audio updates.
- **Owners, stacking, skip routing and audio restoration:** See
  [Concurrent cinematics](#concurrent-cinematics-892).
- **Checkpoints:** See [Save, Load, and Rollback](#save-load-and-rollback-891).
- **Failure recovery:** Missing prepared media, mandatory asset load failures, video decode errors,
  or audio start failures surface a `Warning` diagnostic and resolve the awaiting Scene or Lua
  caller safely without stranding Flow or faulting the `RuntimeSession`.

## Concurrent cinematics (`#892`)

Several cinematics can play at once, including the same Video Asset more than once. Each playback has
its own operation ID, handle, playhead, soundtrack voice, volume, mute, subtitles and placement.
Starting one never replaces another.

### Owners

A cinematic stops when its owner ends. Movies with other owners keep playing.

| Scene `owner` | Lua `owner` | Ends when |
| --- | --- | --- |
| `invocation` (default) | `scene` (default) | The Scene Invocation that started it ends, including a detached one |
| `active-room` | `current-room` | That visit to the Current Room ends |
| Not available | `room` with an optional `room` ID | That Room stops being current |
| `runtime-session` | `session` | The session ends or is replaced |

Dialogue, Shell and Continuous Stage owners are rejected. A movie whose owner ended while its media was
still being prepared is cancelled in the same flush that would have started it.

### Stacking

- `order` is a 32-bit integer, `0` by default. A higher value draws in front. Equal values draw the
  later start in front, and Save, Load and Rollback keep that start order.
- Each movie's `background` covers the movies behind it. Use `background: null` for an inset movie.
- Subtitles draw above every movie picture. When several movies show a line, the foremost movie's line
  is at the bottom and the others stack above it.
- `noveltea.presentation.video_playback()` without an exact handle finds the most recently started
  match, not the foremost one. Keep the handle, or filter by `event`, to address one of several movies.

### Skip routing

`PresentationCoordinator::cinematic_skip_target` picks one movie for each deliberate skip:

1. The foremost live movie with `allowPlayerControls: true` is the target. Paused and stopped movies
   are still live and count.
2. Its `skipPolicy` is final. If it refuses, the press is used up and no other movie is skipped.
3. Without such a movie, an opted-out movie that blocks Flow uses up the press.
4. Otherwise the press reaches the finite presentation work or gameplay beneath the movies.

Set `allowPlayerControls: false` on a movie that plays beside gameplay. An asynchronous movie that
allows player controls takes every skip press while it is live, even with `skipPolicy: "never"`.

### Audio restoration

Each playback holds its own `Pause` or `Duck` request on Music and Ambience. Completion, stop, skip,
failure, cancellation and owner expiry release only that playback's request, in any order. The tracks
unpause when the last `Pause` request is released, staying ducked while a `Duck` request remains, and
return to full level when the last `Duck` request is released.

The audio backend reports seek results through one queue. `RuntimeAudioAdapter` is its only reader and
passes on what it does not own through `take_unclaimed_seek_outcomes()`. The cinematic host matches
those by voice and generation, so each movie sees only its own.

## Save, Load, and Rollback (`#891`)

`waitForCompletion` (Scene) or `wait` (Lua) decides how a cinematic interacts with checkpoints.

| | Blocking (default) | Asynchronous |
| --- | --- | --- |
| Checkpoint class | `CausalBarrier` | `Disposable` |
| Manual save during playback | Writes the checkpoint retained before the movie | Writes the latest checkpoint, movie included |
| Autosave during playback | Deferred to the next `Checkpoint Boundary` | Written as usual |
| Load or Rollback | Restores the preceding checkpoint; the movie starts again | Continues the movie where the checkpoint recorded it |

- **Quitting during a Deferred Save:** The deferred request lives only in memory. If the player
  quits before the blocking cinematic ends, nothing is written for it, and the slot keeps whatever
  it held before. The next Load restores that earlier checkpoint and the movie starts again.
- **What is saved:** `save-file` v1 stores each live asynchronous cinematic in
  `presentation.cinematics`, in start order: logical owner, Video Asset, audio source and external
  Audio Asset, background mix, placement and `order` (`presentation`), volume, mute, transport (`timeMs` relative
  to the clip range, `speed`, `paused`, `stopped`, `loop`, `range`), `loopCount`, and the Play Video
  Event that started it (`sourceEvent`). Assets are logical IDs, so picture, dub and subtitles are
  resolved again for the active locales. The active cue is not stored; it follows from the position.
- **What is never saved:** operation and playback identities, decoder or audio-voice state, waits on
  the VM, `VideoPlaybackHandle` values, and `:on` callbacks. After Load or Rollback, Lua must resolve
  the movie again with `noveltea.presentation.video_playback(...)` and register its callbacks again.
  Handles from before the restore are stale.
- **Position freshness:** Starting, ending or controlling a movie refreshes the retained checkpoint
  in the same transaction. Position and loop count alone refresh it at most once per second, so a
  restored movie can resume up to about one second before the moment of saving.
- **Restore behavior:** `CinematicPlaybackController::restore` applies the transport before the first
  frame is shown. Audio starts paused and is sought to the picture before it becomes audible. Markers
  at or before the restored position count as already emitted, so their callbacks do not repeat.
  Later `video-playback` and playback `wait` Events in the same Scene Invocation still find the movie
  through its `sourceEvent`.
- **Media changes:** If the resolved picture is shorter than the saved range, the range ends at the
  picture's end. A movie whose media is unavailable is dropped with the `Warning`
  `presentation.cinematic_restore_unavailable`, and the Load or Rollback still succeeds.
- **Rejected Load or Rollback:** The live movie resumes from where it was playing.
- **Finished movies** leave the session state and are not restored. A stopped movie is still live and
  is restored stopped.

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
