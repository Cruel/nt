# Allow direct Video Asset placement and separate cinematic playback

Amended: 2026-12-27 (#988 / #1003 — accepted design, pending implementation: allow direct Stage video placements to opt into their embedded soundtrack and optional spatialization via [ADR 0025](0025-stage-local-spatial-audio.md), while keeping silent-by-default placement, silent Animation motions and masks, shared video-only picture + separate audio preparation, and dedicated Cinematic Playback).

Direct placement on a Stage will reference a Video Asset. Automatically creating an Animation for
each clip would add records for authors to name, maintain and share even when they only want to
place a single visual. Authors can still choose an Animation for reusable named motions and markers.

Direct Stage video placements default to silent, and Animation motions and mask inputs remain
silent. Cinematic Playback synchronizes the picture with embedded or external audio and optional
subtitles, so placing or duplicating a visual cannot unexpectedly start a soundtrack. Both uses can
reference the same source.

## Stream separation and synchronization

- Prepared Video pictures are **video-only**; extracted audio is a separate artifact shared by
  Cinematic Playback and audible direct Stage video placements. A Source Video used both as a
  silent Stage visual and as an audible placement or cinematic shares one picture encode, and
  silent-only uses never package source audio tracks.
- Cinematic Playback uses the active audio clock as master when audio is audible and unmuted,
  falling back to the gameplay/presentation clock when silent or muted. Positive playback speed
  controls remain supported; audio behavior outside `1.0×` (pitch preservation vs. muted fast
  playback) and drift-correction thresholds are explicit implementation choices rather than silent
  defaults. On Web, blocked autoplay pauses cleanly until user gesture with a visible resume state.
- New Scene and Lua playback commands extend existing runtime seams
  (`StageTransitionBackend::control_motion`, `StagePresentationBackend::motion_position`,
  `StageSpriteKey`, and presentation-coordinator ownership of `Presentation Operation`s) instead of
  introducing a parallel playback subsystem. Only playback explicitly controlled by Scene or Lua
  persists across Save, Load, and Rollback; ambient autoplay may restart. Lua handles and callbacks
  are not persisted across Hydration and must be re-registered if needed.

## Amendment: Opt-in embedded audio on direct Stage videos

Accepted design, pending implementation in #1003 (under #988). Current runtime builds keep all
direct Stage video placements silent until #1003 lands.

- A direct `kind: video` Stage Visual (including inline Stages and Nodes inside Compositions) may
  opt into its embedded soundtrack via `visual.audio` (omitted = silent). An empty block enables
  ordinary stereo at full volume; optional `mode` (`pan` or `spatial`) and #988 attenuation/cone
  settings route the voice through the mounted Stage's spatial audio evaluator in
  [ADR 0025](0025-stage-local-spatial-audio.md).
- The existing Stage Playback Instance owns playback timing (trim, active range, loop, visual
  clock, transport commands, seeks, and restoration) and synchronizes one Ambience voice per
  playing occurrence to source time without altering markers, waits, or completion, muting outside
  `1.0×`. Multiple Cameras or Render Surfaces viewing the same Stage never duplicate the sound.
- Embedded Stage video audio counts toward the shared mounted-Stage voice budget alongside Audio
  Sources, uses the same Stage audibility and transition envelopes, and writes no separate audio
  cursor or override.
- Animation motions and mask inputs remain silent. Cinematic Playback remains the dedicated
  mechanism for cutscenes, external dubs, subtitles, and background audio ducking/presentation
  controls.
