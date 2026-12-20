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
- **Silent-use exclusion:** Video Assets referenced only by silent Stage visuals or Animation
  motions never extract or ship `cinematicAudio`. Package assembly rejects `cinematicAudio` on
  silent-only Video Assets with `runtime_package.unexpected_cinematic_audio`.
- **Silent cinematic sources:** A cinematic Video Asset whose source has no audio track prepares its
  video-only picture with `cinematicAudio` omitted and plays cleanly on the gameplay clock.
- **Localization:** Localized Video Asset variants resolve both their localized picture entry and
  their localized `cinematicAudio` entry per supported locale.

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

- **Scene Event (`play-video`):** Defaults to `owner: "invocation"`, `waitForCompletion: true`, play
  once, fullscreen `Fit` over the Stage (black letterbox bars, below Shell/Pause UI), and pausing
  existing Music and Ambience tracks for the duration of playback.
- **Lua API:** `noveltea.presentation.play_video(asset, options)` (defaults `wait = true`,
  `owner = "scene"`) and `noveltea.presentation.play_video_and_wait(asset, options)` return
  `(ok, err, outcome)` where `outcome` is `"completed"`, `"failed"`, or `"started"` (when
  `wait = false`).
- **Owner lifetime & audio restoration:** Ending the owning Scene Invocation cancels active
  cinematic playback immediately and restores underlying Stage presentation and previously paused
  Music and Ambience tracks. Completion and playback failure restore them identically.
- **Deferred Save & Checkpoints:** Blocking `PlayVideoOperation` holds
  `CheckpointClass::CausalBarrier`, deferring save requests through blocking playback until the
  next `Checkpoint Boundary`. Restoring the preceding checkpoint starts the movie again cleanly.
- **Failure recovery:** Missing prepared media, mandatory asset load failures, video decode errors,
  or audio start failures surface a `Warning` diagnostic and resolve the awaiting Scene or Lua
  caller safely without stranding Flow or faulting the `RuntimeSession`.
