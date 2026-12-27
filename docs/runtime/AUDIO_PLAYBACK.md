# Audio Playback

How the runtime plays, saves and replays audio. Lua signatures and options are in
`engine/contracts/lua-api.json`. Author advice is in `editor/agent-kit/guides/audio-and-video.md`.

## Path

Scene, Dialogue and Lua requests become a typed `AudioOperation`.
`RuntimePresentationBridge` orders it, `engine/src/runtime_audio_adapter.cpp` finds the asset and
track, and `AudioSystem` (`engine/src/audio/`) plays it. Lua and `SessionState` never hold a backend
handle or a file path.

- Audio starts only from a loaded `AssetLease<AudioAsset>`, kept for as long as the sound plays. A
  missing lease blocks or fails the publication. It never loads the file synchronously.
- Purpose, owner, pause policy, completion and skip behavior are independent settings.
- A Scene audio cue may carry an **Audio Spatial Binding** (`spatialBinding`): a `scene-actor` slot or a
  `room-anchor`. `SessionState::resolve_audio_pan` turns its position relative to Camera View into stereo
  pan. Desired loops save the binding, not the resolved pan. The `sc2:` projection still hashes the field
  under its former name, so identities did not change; no reader accepts that name.

## Two kinds of audio

**Transient** playback is an operation. Each `audio.play()` is a separate sound. `audio.stop(purpose)`
affects only transient sounds of the same owner. UI sound is always disposable, ignores gameplay
pause and cannot block gameplay.

**Desired** loops (Music and Ambience) are saved state, keyed by instance and owner. `set_music()` uses
the reserved instance `background-music`. Saves keep the asset, volume, fade policy, replacement key
and `loopRange`, but not `startMs` or the current position.

Ending an owner stops its transient sounds and removes its loops and filters.

## Stereo position

`evaluate_acoustics()` (`engine/include/noveltea/core/acoustic_evaluator.hpp`) turns source and listener
poses into one pair of left and right gains. Distance, cone, cutoff, Stage audibility and transition weight
are already included. Playback and the Inspector must share it and must not recompute any part. It has no
authored caller yet. [ADR 0025](../adr/0025-stage-local-spatial-audio.md) has the reasons and the
planned use.

Each voice runs in this order: decoded stereo, Voice meter, optional mono fold, pitch, stereo gains,
instance filters, bus filters and ducking, player volume.

- Pass evaluated gains in `stereo_gains`, which replaces numeric `pan`. Set `mono_fold` when the
  evaluator reports `Spatial`. Pan-only playback keeps its stereo.
- The first gains apply from the first frame. Later changes ramp over 5 ms of mixer time, whatever
  the pitch. Repeating the same gains does not restart the ramp.
- `set_track_pitch()` bounds pitch to [0.25, 4] and ignores nonpositive or nonfinite values.
- The mixer is always stereo. Miniaudio converts to the device layout at output, and its own
  spatialization and panner stay unused.

## Volume and ducking

- Six buses share five player volumes: UI Sound uses the Sound Effect volume.
- Project mix, instance gain, ducking and player volume are separate factors.
- Voice ducks Music and Ambience, using the Project's `voiceDucking` settings. Overlapping voices do
  not restart the attack. A cue can opt out with `duck: false`.
- Ducking uses rendered audio time, not gameplay time. It resets only after a new session is accepted.

## Filters

- A declaration is identified by declaring owner, target and filter kind.
- When several owners declare one, the active owner wins in this order: Dialogue, Scene, current Room,
  named Room, session.
- Declarations for a missing instance are kept. Ending the instance does not remove them.
- Saves always contain `presentation.desiredAudioFilters`, even when empty. They hold parameters, not
  filter history or fade progress.
- UI Sound is never filtered. Stage Controllers cannot change filters.
- Skip jumps to the target value. A normal zero-length change still avoids clicks.

## Loops and seeking

- Loop bounds are half-open PCM frame ranges. Changing only the range does not restart the track.
- The mixer callback never opens, decodes, seeks, allocates or waits. The owner thread prepares pages.
- `audio.seek()` moves an existing sound. It is disposable and is not saved. A loop must already be in the
  saved state for its owner, or the call fails with `audio.seek_instance_missing`.
- A loop seek past the end goes to the loop start (`audio.seek_out_of_range`). A one-shot seek past the
  end completes it (`audio.seek_clamped_eof`).
- `audio.seek_failed` cancels an awaited one-shot, ends another one-shot, and leaves a loop where it
  was.

## Replacing the running game

The old game's audio keeps playing while the candidate's tracks wait, paused, with a separate playback
generation. A rejected candidate removes only its own tracks.

## Language changes

- Voice looks for the voice language, then the text language and its parents, then the base asset. An explicit
  "source" entry ends the search. Other audio uses the text language.
- `audioLocales` in `i18n/project.yaml` declares languages that have voice only.
- A text-language change replaces the file behind active sounds and keeps the operation and its
  waiter. The new file starts at the equivalent position when the backend can report one. Unchanged
  files are left alone, and a newer change cancels an older one.
- A voice-language change affects later sounds. It does not replace active tracks.

## Replay

The recording keeps accepted seek receipts and the end of each awaited sound, matched by order and
meaning instead of backend handles. During replay, real audio endings wait for the recorded one. Seeks
are not repeated on the backend.

## Tests

- `noveltea_domain_tests`: `tests/core/acoustic_evaluator_tests.cpp`
- `noveltea_host_tests`: `tests/script/runtime_audio_adapter_tests.cpp`,
  `tests/host/miniaudio_build_mode_tests.cpp`
- Preview audio and the backend: `tests/host/audio_preview_adapter_tests.cpp`,
  `apps/sandbox/tests/audio_dsp_smoke.cpp`

The device-free backend renders 48 kHz stereo without hardware or sleeps.
