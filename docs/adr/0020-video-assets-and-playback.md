# Allow direct Video Asset placement and separate cinematic playback

Direct placement on a Stage will reference a Video Asset. Automatically creating an Animation for
each clip would add records for authors to name, maintain and share even when they only want to
place a single visual. Authors can still choose an Animation for reusable named motions and markers.

Stage visuals and Animation motions will remain silent. Cinematic Playback will synchronize the
picture with embedded or external audio and optional subtitles, so placing or duplicating a visual
cannot unexpectedly start a soundtrack. Both uses can reference the same source.

## Stream separation and synchronization

- Prepared Video pictures are **video-only**; extracted cinematic audio is a separate artifact. A
  Source Video used both as a silent Stage visual and as a cinematic shares one picture encode, and
  silent uses never package source audio tracks.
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
