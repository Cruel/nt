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
- A Scene audio cue, a Dialogue Voice or sound-effect cue, and the `noveltea.audio` play and loop calls may
  carry an **Audio Spatial Binding** (`spatialBinding`, or `spatial_binding` in Lua). See [Stereo position](#stereo-position). It borrows only a pose: owner, waits, skip,
  speech and ducking stay as they are without it. Desired loops save the binding, not the mix.
- The `sc2:` projection still hashes the Scene field under its former name, and a Dialogue cue omits an
  absent binding, so existing identities did not change. No reader accepts the former name.

## Three kinds of audio

**Transient** playback is an operation. Each `audio.play()` is a separate sound. `audio.stop(purpose)`
affects only transient sounds of the same owner. UI sound is always disposable, ignores gameplay
pause and cannot block gameplay.

**Desired** loops (Music and Ambience) are saved state, keyed by instance and owner. `set_music()` uses
the reserved instance `background-music`. Saves keep the asset, volume, fade policy, replacement key
and `loopRange`, but not `startMs` or the current position.

**Attached** loops come from an **Audio Source** on a Stage Node. See [Audio Sources](#audio-sources).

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
- A named `room` must be the current one, except for a desired loop, which waits for it.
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
  ends. Neither moves to a replacement occurrence.

**Desired loops.** A bound loop follows whatever occurrence presents its target.

- `SessionState::admit_desired_audio()` admits a new loop. It turns `active-room` into the Room that is
  current, so a Node with the same name in another Room stays silent.
- The target must be compiled (a Room Anchor, an authored Room slot, a Room cast entry or a Character), or be
  presented now by an owner that lasts as long as the loop. A Session loop therefore rejects a Stage
  mounted only for this visit and a scoped actor of a Scene.
- While its target is not presented, a loop is **dormant** (`PresentationDesiredAudio::dormant()`). It has no
  voice and no lease, and its Asset is not required. Leaving applies the fade-out. Returning applies the
  fade-in and starts from the beginning, without `startMs`, in the current language and with its filters.
- Leaving a Room makes its bound loops dormant even when the next Room mounts the same continuous Stage.
- Seeking a dormant loop succeeds and matches nothing.

**Controller effects.** `ctx:play_sfx` takes a live Node handle instead of a target, and the Node may be
transient. The effect starts with the next drawn frame, because a Node spawned in the same callback has no pose
earlier. Until then it holds its lease and counts against the 16 voices. If the Node has ended by that
frame, the effect is dropped with a warning.

Each voice runs in this order: decoded stereo, Voice meter, optional mono fold, pitch, stereo gains,
instance filters, bus filters and ducking, player volume.

- Pass evaluated gains in `stereo_gains`, which replaces numeric `pan`. Set `mono_fold` when the
  evaluator reports `Spatial`. Pan-only playback keeps its stereo.
- The first gains apply from the first frame. Later changes ramp over 5 ms of mixer time, whatever
  the pitch. Repeating the same gains does not restart the ramp.
- `set_track_pitch()` bounds pitch to [0.25, 4] and ignores nonpositive or nonfinite values.
- The mixer is always stereo. Miniaudio converts to the device layout at output, and its own
  spatialization and panner stay unused.

## Audio Sources

`audioSource` on a Node loops one clip at the Node's pivot. It works in Canvas and World Stages, beside a
drawable and inside a Composition, but not on the Composition mount itself.

| Field | Values |
| --- | --- |
| `asset`, `playback` | An audio Asset, and `loop`, the only mode |
| `purpose` | `ambience` (default) or `sound-effect` |
| `playing` | `true` by default |
| `gain`, `pitch` | 0 to 1 and 0.25 to 4, both 1 by default |
| `loopRange` | `inherit` (default) for the Asset's `audioLoop` markers, `full`, or `{ startMs, endMs }` |
| `pausePolicy` | `gameplay` (default) or `unscaled` |
| `mode`, `attenuation`, `cone` | As for a binding. `mode` defaults to `spatial`. |

- The mounted occurrence owns the voice. It starts when the revision commits and ends when the occurrence
  leaves, so two mounts of one Composition play two loops. Load and Rollback mount it again and start the clip
  from its beginning. Moving, muting or saving does not restart it.
- It is not desired audio. `audio.stop`, `audio.seek`, instance filters and owner cancellation do not reach it.
  Bus filters, player volume and ducking do.
- `audioSource.gain` and `audioSource.pitch` are
  [attachment parameters](../architecture/SPATIAL_STAGE_CONTRACTS.md#attachment-parameters). Gain joins the
  evaluated stereo gains, pitch goes to the live voice, and both use the final values of the drawn frame.
- A muted source keeps its voice, so its phase keeps advancing.
- The clip of every playing source is a mandatory lease, also on a hidden Stage. At most 32 playing sources may
  be mounted, muted ones included. More reject the revision (`spatial.audio_source_limit`), and the previous one
  keeps playing.
- A source with `playing: false` loads nothing and takes no voice. Playing again starts the clip from its beginning.
- `playing` and `loopRange` are discrete, so they are not attachment parameters. A Boolean Composition input
  may bind `audioSource.playing`. The value is resolved in this order, last wins: declaration and inputs, Stage
  resolve hook, Room resolve hook, saved override. The result is written into the published `AudioSource`.
- A hook only edits its draft (`noveltea.stage_presentation.set_audio_playing` and `set_audio_loop_range`).
  Nothing sounds until the revision commits. Clearing a value in the Room hook shows the Stage hook's value.
- Saved overrides come from `set-stage-audio-playing`, `set-stage-audio-loop-range` and the same two setters in
  `noveltea.stages`. `null` or an explicit `nil` clears one. In Lua a missing argument is an error, not a clear.
  `inherit` is an override that selects the Asset's markers, so it is not the same as clearing.
- Overrides live in `StageAudioState` and are saved as `audioPlayback` on the Node's row. A Stage Controller
  cannot write them.
- A new range primes only after the revision commits. The old range plays until it is ready, then the bounds swap
  at a block boundary. A range outside the decoded clip reports `audio.loop_range_out_of_bounds` and loops the
  whole file. An unchanged range keeps the phase.
- Limitation: a source in a transient Composition that a Stage Controller spawns does not play, because such
  Compositions are not part of the published Stages.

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
- Target resolution and loop admission: `[spatial-audio]` in `tests/core/session_state_tests.cpp`; Dialogue
  cues, Lua options and Room visits in `tests/script/typed_runtime_session_audio_tests.cpp`
- Audio Source voices: `[spatial-audio]` in `tests/script/runtime_audio_adapter_tests.cpp`; the voice limit in
  `tests/core/composition_contract_tests.cpp`; levels in `tests/core/stage_acoustics_tests.cpp`
- `noveltea_host_tests`: `tests/script/runtime_audio_adapter_tests.cpp`,
  `tests/host/miniaudio_build_mode_tests.cpp`
- Preview audio and the backend: `tests/host/audio_preview_adapter_tests.cpp`,
  `apps/sandbox/tests/audio_dsp_smoke.cpp`

The device-free backend renders 48 kHz stereo without hardware or sleeps.
