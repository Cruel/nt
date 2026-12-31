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

## Four kinds of audio

**Transient** playback is an operation. Each `audio.play()` is a separate sound. `audio.stop(purpose)`
affects only transient sounds of the same owner. UI sound is always disposable, ignores gameplay
pause and cannot block gameplay.

**Desired** loops (Music and Ambience) are saved state, keyed by instance and owner. `set_music()` uses
the reserved instance `background-music`. Saves keep the asset, volume, fade policy, replacement key
and `loopRange`, but not `startMs` or the current position.

**Attached** loops, one-shots and intervals come from an **Audio Source** on a Stage Node. See [Audio Sources](#audio-sources).

**Stage video soundtracks** follow the picture of a direct Stage video. See [Stage video audio](#stage-video-audio).

Ending an owner stops its transient sounds and removes its loops and filters.

## Stereo position

`evaluate_acoustics()` (`engine/include/noveltea/core/acoustic_evaluator.hpp`) turns source and listener
poses into one pair of left and right gains. Distance, cone, cutoff, Stage audibility and transition weight
are already included. Playback and the Inspector must share it and must not recompute any part. [ADR 0025](../adr/0025-stage-local-spatial-audio.md) has the reasons.

**Listener.** Each mounted Stage has one, whatever its number of outputs. It is the Camera of the first
visible viewport output in authored order; Render Surface feeds never listen. A Stage's `audioListener` names
one of its own Nodes instead, which borrows that Camera's lens, or the Stage default. A Stage with no
listener is silent, but its sounds keep playing. The implicit listener follows the drawn view, so it moves
through a Camera Selection blend. An unavailable `audioListener` also warns once per mount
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

`audioSource` on a Node plays one clip at the Node's pivot. It works in Canvas and World Stages, beside a
drawable and inside a Composition, but not on the Composition mount itself.

| Field | Values |
| --- | --- |
| `asset` | An audio Asset |
| `playback` | `loop`, `one-shot` (plays when triggered) or `interval` (plays again and again with a random delay) |
| `purpose` | `ambience` or `sound-effect`. A one-shot defaults to `sound-effect`, the others to `ambience`. |
| `playing` | `true` by default. Not on a one-shot. |
| `gain`, `pitch` | 0 to 1 and 0.25 to 4, both 1 by default |
| `loopRange` | Loops only. `inherit` (default) for the Asset's `audioLoop` markers, `full`, or `{ startMs, endMs }` |
| `minIntervalMs`, `maxIntervalMs` | Intervals only, both required. Whole numbers from 1 to 86,400,000, ascending. |
| `pitchJitter` | One-shots and intervals only. 0 (default) to 12 semitones. |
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
- The clip of every playing source is a mandatory lease, also on a hidden Stage, so a trigger or an interval never
  waits for a load. At most 32 playing loops may be mounted, muted ones included. More reject the revision (`spatial.audio_source_limit`), and the previous one
  keeps playing.
- A source with `playing: false` loads nothing and takes no voice. Playing again starts the clip from its beginning.
- `playing` and `loopRange` are discrete, so they are not attachment parameters. A Boolean Composition input
  may bind `audioSource.playing`, except on a one-shot. The value is resolved in this order, last wins: declaration and inputs, Stage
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
- An Asset input whose `allowedKinds` is exactly `[audio]` may bind `audioSource.asset`. Export packages every clip
  such an input can select, but only the effective one is loaded. A new clip loads before the revision commits, and
  a failure keeps the old playback. A loop then crossfades to the start of the new clip, an interval waits a fresh
  delay, and a one-shot that already sounds finishes on its old clip.
- Limitation: a source in a transient Composition that a Stage Controller spawns does not play, because such
  Compositions are not part of the published Stages.

### One-shots and intervals

- `trigger-stage-audio`, `noveltea.stages.trigger_audio(stage_id, path)` and a Stage Controller's
  `node:trigger_audio()` fire a one-shot. Triggering a loop or an interval is an error. Nothing can wait for a
  trigger: use a cue for that.
- A one-shot has one voice. A retrigger silences the old voice over 5 ms while the new one starts. Triggers that
  arrive before that tail ends become one.
- An interval waits a random delay between its bounds, plays, and waits again after the clip ends. It also waits
  first after mounting, enabling, Load and Rollback. The delay runs on gameplay or unscaled time, as `pausePolicy`
  says, and goes on while the source is muted. `playing: false` fades the clip out and drops the delay.
- `pitchJitter` picks one offset between minus and plus its value for each firing. The offset stays while
  `audioSource.pitch` changes, and the result stays within 0.25 to 4. Delays and offsets use a generator of their
  own for each occurrence, so they never change gameplay random numbers.
- Loops, one-shots and intervals share 32 voices, and loops go first. A new loop retires the one-shot or interval
  voice that started earliest, with the Node key breaking ties. Without a free voice a one-shot is dropped and an
  interval waits again. Each source reports `runtime_audio.source_voice_limit` once. Cues, Controller effects and
  fading tails do not count.
- None of this is saved. A trigger travels to the adapter as a serial on the mounted Node
  (`SessionState::stage_audio_triggers`), so refreshing a Stage does not fire it again.

## Stage video audio

`visual.audio` on a direct `kind: video` Visual plays the video's own soundtrack. Without it the video is
silent. Animation motions and masks have no such field.

| Field | Values |
| --- | --- |
| `volume` | 0 to 1, 1 by default |
| `mode` | Omit it for ordinary stereo. `pan` or `spatial` tracks the Node, as for a binding. |
| `attenuation`, `cone` | Only with `mode: spatial` |

- The video keeps the only clock. Each drawn frame hands the adapter one `StageVideoCursor` per audible video,
  drawn or hidden, and `RuntimeAudioAdapter::present_videos` keeps at most one voice at that position. No audio
  state is saved: Load and Rollback restore the video, and the voice joins it.
- A voice plays only while the picture runs at 1x. A pause, stop, other speed or withheld browser output ends it,
  and the next audible frame starts a new voice at the current picture position. Starts and ends ramp over 5 ms.
- A seek, range or restart that moves the picture more than 20 ms starts a new voice, and so do four frames in a row
  more than 40 ms apart. The picture never waits for or follows the sound.
- A loop wraps on the exact sample when the soundtrack covers it. A shorter soundtrack stays silent until the
  picture returns to a part that it covers.
- It uses the Ambience bus with its filters, ducking and player volume. A Stage without a listener is silent, also
  in stereo, while playback goes on. Culling and the number of views change nothing.
- `spatial` in a World Stage folds to mono. `pan`, and `spatial` on a Canvas, keep both channels.
- Every mounted audible video with a soundtrack counts as one of the 32 voices. The limit of a revision counts
  every mounted audible video, also a paused one or one without a track, because a later control cannot be refused
  for lack of a voice.
- Commands for desired audio, Audio Sources and cinematics do not reach it. Use the video's playback controls.
- A placeholder is silent. A soundtrack that finishes preparing during Play starts with the next Stage revision.
  Focused editor previews are silent.
- The runtime uses the same extracted file as Cinematic Playback. See
  [Media Preparation & Stream Separation](CINEMATIC_PLAYBACK.md).

## Stage transitions and Skip

A whole-Stage transition overlaps the attached voices of both sides: Audio Sources and Stage video soundtracks.
`p` is the eased progress of the picture, from `StageAcousticFrame::transition`.

| Transition | Outgoing | Incoming | Mounted on both sides |
| --- | --- | --- | --- |
| Dissolve, Material | `cos(πp/2)` | `sin(πp/2)` | 1 |
| Fade through color | `max(1 − 2p, 0)` | `max(2p − 1, 0)` | `abs(1 − 2p)` |

- The bridge passes the operation to `prepare_desired()`. The handoff starts when the revision commits, so a rejected
  Room, and a session replacement that fails, leave the old mix as it was.
- Outgoing voices keep their lease and the last mix of the pose and listener they left. No Controller runs for them.
  They are matched by occurrence, so a later revision cannot adopt them. An outgoing video keeps following its own
  picture, whose cursor comes from the retained source frame.
- The handoff ends with the first drawn frame that has no transition, with a Skip, on reset, or when another
  transition starts. That one continues from the level a voice had reached.
- One frame can skip the midpoint of a Fade, and several frames can fall into one mixer block. The first frame past
  the midpoint therefore sets `through_silence`, which makes the mixer hold a full 5 ms ramp to zero before any rise.
- The weight is part of the stereo gains, before filters, so bus reverb tails ring on. Cues, desired loops and
  Controller effects are not attached: they keep their own fades and limits.
- Room Camera blends and tracks have no weights. The one mix follows the drawn Camera, also in the first frame.
- Each side is limited to 32 voices, so at most 64 overlap (`max_overlapping_audio_voices`). A source on both sides
  counts once. The outgoing side does not use up the 32 voices of the new one.
- Cut has no overlap. Voices end over their usual short fade.

A **Skip** settles directly on the final soundscape.

- A skipped operation ends its handoff at once, without the dip.
- A skipped revision fires no triggers and restarts pending interval delays. A trigger dropped here does not fire later.
- Unchanged loops play on. New loops and videos stay silent until two frames were drawn without another skipped
  revision, so Rooms passed on the way are never heard. A Skip that a pending load delays still counts as one.
- Sounds that already play finish, and cues keep their own skip behavior.

## Volume and ducking

- Six buses share five player volumes: UI Sound uses the Sound Effect volume.
- Project mix, instance gain, ducking and player volume are separate factors.
- Voice ducks Music and Ambience, using the Project's `voiceDucking` settings. Overlapping voices do
  not restart the attack. A cue can opt out with `duck: false`.
- Ducking uses rendered audio time, not gameplay time. It resets only after a new session is accepted.

## Voice Playhead and Dialogue Voice serialization

`RuntimeAudioAdapter::voice_playhead()` exposes a backend-neutral `core::VoicePlayheadSample`
(`engine/include/noveltea/core/voice_playhead.hpp`) keyed by exact `core::AudioOperationId`, returning the
monotonic playback-start sequence (`start_sequence`), resolved physical recording `core::AssetId`,
`speech_sync` flag, `active`/`playing` status, monotonic playback generation, per-occurrence `rms`, and
current position in absolute recording milliseconds (including `startMs`).

- `start_sequence` is assigned inside `RuntimeAudioAdapter` when a Voice track actually starts playback
  (never from `AudioOperationId`, which synchronized Dialogue Voices allocate when queued) and is preserved
  across seeks and `textLocale` recording replacements (while `playback_generation` advances on locale swap).
- `VoicePlayheadSample::available()` reports **position availability** (`status == Active`, live track, and
  valid `position_ms`). `VoicePlayheadSample::eligible()` reports **occurrence eligibility** (`active`,
  unpaused, `speech_sync: true`, `start_sequence > 0`, and resolved physical Asset).
- When an eligible Voice temporarily lacks a valid `position_ms` (in-flight seek or missing/non-finite/negative
  backend position), `voice_playhead()` returns `status = Unavailable` (`available() == false`) while keeping
  `active = true`, `start_sequence`, and its isolated per-occurrence `rms` so `voice_playheads()` and
  `select_voice_playhead()` retain that occurrence without switching to an older Voice or falling back to text.
- `RuntimeAudioAdapter::select_voice_playhead()` and `core::select_voice_playhead()` select the highest
  `start_sequence` among active, non-stopping, unpaused `AudioPurpose::Voice` tracks with `speechSync: true`
  for a `CharacterId` (covering Dialogue Voice Cues, Scene Audio Cues, and Lua `noveltea.audio.play` with
  `purpose = "voice"` and `speaker`, and excluding `speechSync: false` barks).
- Simultaneous recordings by the same speaker keep distinct Voice Playheads and isolated per-occurrence `rms`.
  Speaker-level RMS `SpeechSignalFrame` continues operating unchanged for legacy speech-reactive consumers.
- Playhead reads return `active = false` / `Unavailable` across candidate replacement, active locale
  replacement, stopping/ended voices, and stale playback generations.
- Mixer handles, decoder positions, and raw audio timestamps never enter `SessionState` or Save File V1.

Within a Dialogue Line (`RuntimeSession`), speech-synchronized (`speechSync: true`) Voice cues serialize in
order under the Line's causal lifetime:

- A single eligible speech-synchronized line-start Voice cue (`start: 0`) covers the Line automatically.
- Voice cues start when reveal crosses their start boundary (including `0`) before any playhead wait.
- Revealing rapidly across multiple synchronized Voice cues queues subsequent recordings in order so they
  never overlap; each queued Voice starts when the preceding one finishes.
- On a synchronized Voice cue, `waitForCompletion: true` gates Line completion (`can_continue` / `Continue`)
  without blocking subsequent mid-line cues during that Voice's span. Unsynchronized (`speechSync: false`)
  awaited Voice and SFX cues keep their blocking cue-traversal behavior.
- Click-ahead and Voice catch-up (`keeps_voice` on `AdvanceDialogueRevealInput`) queue synchronized Voices like
  ordinary reveal, although they drop disposable effects. Unsynchronized Voices keep their `skipBehavior`.
- Manual `Continue` stops the active synchronized recording and discards remaining queued recordings when
  none requires completion. `autoWaitForVoice` waits across active and queued Line recordings; Skip honors
  each cue's `skipBehavior` (`stop`, `suppress`, `play`); Replay settles serialized Voice boundaries from
  recorded audio outcomes rather than live mixer timing.

### Reveal and Expressions from the playhead

`core::sample_line_voice()` turns a playhead into a `LineVoicePosition`: normalized reveal progress for the span
of the active Voice. It needs a prepared track for the exact Dialogue, Line, Voice Cue and text language, whose
length equals the span. The adapter keeps the timing of the physical recording it is playing, so a language
switch changes both together. `GameHost` samples it for two readers:

- ActiveText paces its reveal with it. See [Text driven by a Voice](../rendering/ACTIVE_TEXT.md#text-driven-by-a-voice).
  Only accepted `AdvanceDialogueRevealInput` progress crosses cues.
- `RuntimeSession::set_line_voice_position()` selects the temporary Expression span. A span that overlaps the
  Voice's range follows the Voice, so the face keeps acting after a click-ahead, above the latest durable
  Expression. Other spans, and all spans once the Voice ends or has no matching timing, follow the reveal
  position. During a seek the last sample stays until the playhead returns. The player's **Synchronize text to
  voice** setting affects only the text, so Expressions follow the Voice even when it is off.

The position is disposable. It is not saved, does not exist after Load or Rollback, and is ignored while recorded
audio is replayed.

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
- Transitions and Skip: `[stage-transition]` in `tests/script/runtime_audio_adapter_tests.cpp` and
  `tests/host/miniaudio_build_mode_tests.cpp`
- Stage video audio: `[stage-video-audio]`. Rendered PCM against the picture in
  `tests/host/miniaudio_build_mode_tests.cpp`, cursors in `tests/render/world_transition_tests.cpp`
- `noveltea_host_tests`: `tests/script/runtime_audio_adapter_tests.cpp`,
  `tests/host/miniaudio_build_mode_tests.cpp` (including `[voice-playhead]`)
- Voice-driven reveal and Expressions: `[voice-reveal]` in `tests/ui/active_text_presenter_tests.cpp` and
  `tests/script/typed_runtime_session_expression_span_tests.cpp`
- Dialogue Voice serialization: `[voice-playhead]` in `tests/script/typed_runtime_session_audio_tests.cpp`
- Preview audio and the backend: `tests/host/audio_preview_adapter_tests.cpp`,
  `apps/sandbox/tests/audio_dsp_smoke.cpp`

The device-free backend renders 48 kHz stereo without hardware or sleeps.
