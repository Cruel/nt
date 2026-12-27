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
- A Scene audio cue, Dialogue Voice cue or Dialogue sound-effect cue may carry an **Audio Spatial Binding**
  (`spatialBinding`). See [Stereo position](#stereo-position). It borrows only a pose: owner, waits, skip,
  speech and ducking stay as they are without it. Desired loops save the binding, not the mix.
- The `sc2:` projection still hashes the Scene field under its former name, and a Dialogue cue omits an
  absent binding, so existing identities did not change. No reader accepts the former name.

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
are already included. Playback and the Inspector must share it and must not recompute any part. [ADR 0025](../adr/0025-stage-local-spatial-audio.md) has the reasons.

**Listener.** Each mounted Stage has one, whatever its number of outputs. It is the Camera of the first
visible viewport output in authored order; Render Surface feeds never listen. A Stage's `audioListener` names
one of its own Nodes instead, which borrows that Camera's lens, or the Stage default. A Stage with no
listener is silent, but its sounds keep playing. An unavailable `audioListener` also warns once per mount
(`runtime_audio.listener_unavailable`) and never falls back to a Camera.

**Source.** A binding names one exact target, which admission resolves to an `AudioSpatialOrigin`
(`core/audio_spatial_source.hpp`). Nothing searches another owner, Room or Stage.

| `kind` | Target |
| --- | --- |
| `scene-actor` | An actor slot of the Scene. In a Dialogue, of the Scene that called it. |
| `room-anchor` | An Anchor of the current Room, at the center of its transformed bounds. |
| `stage-node` | The pivot of a public Node, by `slotId` and `address`. Composition-private Nodes are rejected. |
| `character-presentation` | One presentation, by `actor`: `character`, `room-cast` (Room, Stage slot and cast entry), `scoped`, or `dialogue-slot` in a Dialogue. |

- `owner` says whose mounts hold the `stage-node` slot: `invocation` (the Scene, or the Scene that called the
  Dialogue), `runtime-session`, `active-room`, or `room` with a `room`. Without it, a Scene uses its own
  mounts and a Dialogue uses the Active Room.
- A named `room` must be the current one. A desired loop on `active-room` saves the Room that was current
  when it started.
- A scoped instance that two owners use is ambiguous and counts as missing.
- Visibility, opacity and culling do not matter.

**Mode.** `mode: spatial` adds distance, `attenuation` and `cone` to the pan, and folds the source to mono.
`mode: pan` keeps full volume and rejects both settings. Sound Effect and Ambience default to `spatial`;
Voice and Music default to `pan`. Cone angles are full opening angles.

- A Canvas Stage has no distance: it keeps the settings, ignores them and pans in stereo. Settings alone never
  make a project need `spatial-3d`.
- An explicit `spatial` mode rejects a nonzero `pan`. With an omitted mode, a World Stage ignores the number
  and warns with `runtime_audio.numeric_pan_ignored`.
- UI Sound, `stop` and `fade-out` cannot carry a binding.
- The fold is fixed when a track starts, so a desired loop restarts if its mode changes the fold.

**Sampling.** `snapshot` keeps the source where it was when the cue was admitted; `track` follows it. Without
`sampling`, Voice tracks and other one-shots take a snapshot. Desired loops always track and reject
`snapshot`. A snapshot is a point in Stage space, so Camera motion and parallax still change its mix.

- `core/stage_acoustics.hpp` elects listeners and resolves targets. `RuntimeAudioAdapter` owns the voices.
- A cue takes its pose from the revision that admits it, including commands of the same frame, even when the
  audio is ready later. `admit_acoustics()` does this without advancing a Controller or Reactive Driver.
- `present_acoustics()` then updates every voice from the final poses of each drawn frame, after
  Controllers and Reactive Drivers. Nothing in this path reaches picking, saves or replay.
- A missing target of a causal cue is an error before any wait starts. A disposable cue is dropped with a
  warning. Both use `runtime.audio_spatial_binding_unavailable`. A Dialogue Voice counts as causal.
- A one-shot that loses its source keeps the last pose. One that loses its mount keeps the last mix until it
  ends. Neither moves to a replacement occurrence. A desired loop does, and is silent in between.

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
- Target resolution: `[spatial-audio]` in `tests/core/session_state_tests.cpp`; Dialogue admission in
  `tests/script/typed_runtime_session_audio_tests.cpp`
- `noveltea_host_tests`: `tests/script/runtime_audio_adapter_tests.cpp`,
  `tests/host/miniaudio_build_mode_tests.cpp`
- Preview audio and the backend: `tests/host/audio_preview_adapter_tests.cpp`,
  `apps/sandbox/tests/audio_dsp_smoke.cpp`

The device-free backend renders 48 kHz stereo without hardware or sleeps.
