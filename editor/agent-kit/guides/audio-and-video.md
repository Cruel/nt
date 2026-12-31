# Audio and Video Authoring Contract

Read this guide for desired vs. transient audio, smooth Voice Ducking, intro-to-loop markers,
seeking, positional sound on Stages, owner-scoped Audio Filters, unified Speech Signals, Stage Video
with or without sound, and shipped synchronized Cinematic Playback. Exact Lua signatures live in
[`../reference/lua-api.md`](../reference/lua-api.md) and [`../types/noveltea.lua`](../types/noveltea.lua);
see [`../examples/audio-voice-speech.md`](../examples/audio-voice-speech.md) for a runnable
voice/speech witness.

## Audio: desired vs. transient and bus isolation

- **Desired audio** (music, ambience, desired loops) persists in Save File Format V1 and restores
  cleanly across Load and Rollback. **Transient audio** (one-shot SFX, disposable Stage Controller
  `ctx:play_sfx`, active playhead cursors) does not persist as desired state.
- `AudioPurpose::UiSound` runs on an isolated bus tracking player `sfx` volume so `sound-effect`
  DSP filters never muffle Shell/UI feedback.
- Signal path order:
  `Source/Instance DSP (HPF → LPF → Reverb) → Bus DSP (HPF → LPF → Reverb) → Smooth Bus Ducking → Bus User Volume → Master Volume`.

## Lua option names

Use `AudioPlayOptions` for one-shots and `AudioLoopOptions` for desired music and ambience.
Lua uses `start_ms`, `fade_ms`, `fade_in_ms`, and `fade_out_ms`. A loop override uses
`loop_range = {startMs = 250, endMs = 4000}`. The two marker keys retain their Asset spelling.
For filters, use `cutoff_hz` and `room_size` in Lua. The camelCase settings below describe YAML.

```lua
local bus = {kind = "bus", purpose = "music"}
local filter = {kind = "low-pass", cutoff_hz = 1200, order = 2}
assert(audio.set_filter(bus, filter, {owner = "session", fade_ms = 150}))
```

## Who hears a Stage

- A Stage has one listener: its first visible viewport Camera in authored order. A Camera that draws to a
  Render Surface never listens, so a Stage with only such Cameras is silent.
- To listen from another place, set `audioListener` on the Stage to a Node it owns, not one inside a Composition:
  `audioListener: { compositionInstances: [], terminal: [ears] }`. While that Node is unavailable, the Stage is
  silent. Its sounds still advance.
- Several viewports do not double a sound. Hiding a Node does not mute its sound.
- In a Stage transition, attached sounds and Stage video soundtracks fade with the picture. A sound mounted on
  both sides plays on. Cues and desired loops keep their own fades.

## Placing a cue on a Stage

A Scene `audio-cue`, or a Dialogue `voice` or `sound-effect` cue, takes its position from an optional
`spatialBinding`. It names one exact target and changes nothing else about the cue.

```yaml
spatialBinding:
  kind: stage-node
  slotId: world
  address: { compositionInstances: [], terminal: [radio] }
  attenuation: { model: linear, maxDistance: 20 }
```

- `kind` is `stage-node`, `character-presentation`, `room-anchor` or `scene-actor`.
- `owner` of a `stage-node` is `invocation`, `runtime-session`, `active-room` or `room` (with `room`).
  Omitted, a Scene uses its own Stages and a Dialogue uses the Active Room.
- `actor` of a `character-presentation` is `{kind: character, character}`,
  `{kind: room-cast, room, slotId, entryId}`, `{kind: scoped, instanceId}` or, in a Dialogue,
  `{kind: dialogue-slot, slotId}`.
- `sampling: track` follows the target and `snapshot` keeps where it was. Voice defaults to `track`,
  other one-shots to `snapshot`. Desired loops always track.
- `mode: spatial` applies distance, `attenuation` and `cone`; `mode: pan` only pans. Sound effects and
  Ambience default to `spatial`, Voice and Music to `pan`. Canvas Stages only pan.
- Do not combine `mode: spatial` with a nonzero `pan`, or `mode: pan` with `attenuation` or `cone`.
- A missing target fails a causal cue or Voice. A disposable sound is dropped with a warning.

Lua takes the same binding as `spatial_binding`, with snake_case fields, in `audio.play`,
`audio.play_and_wait`, `audio.set_loop` and `audio.set_music`:

```lua
assert(audio.set_loop("fountain", "water", "ambience", {
    spatial_binding = {
        kind = "stage-node", owner = "active-room", slot_id = "world",
        address = {terminal = {"fountain"}}, attenuation = {model = "linear", max_distance = 20},
    },
}))
```

- A loop on `active-room` belongs to the Room that is active now, not to the visit. It stops when the
  player leaves and starts from the beginning when they return.
- A loop may name a Room that is not active yet. It waits there, also after Load and Rollback.
- A Session loop rejects a target that ends sooner, such as a Stage mounted only for this visit.
- In a Stage Controller, place a disposable effect at a live Node, which may be transient:
  `ctx:play_sfx("spark", {spatial_binding = {node = child, sampling = "track"}})`.

## Sound from a Stage Node

For a sound that belongs to a place, such as a fan, a door or dripping water, put an `audioSource` on the Node instead of
starting a cue:

```yaml
audioSource:
  asset: fan-loop
  playback: loop
  gain: 0.8
  attenuation: { minDistance: 2, maxDistance: 12 }
```

- `playback: loop` loops while the Stage is mounted. `purpose` is `ambience` or `sound-effect`. Use cues for Voice,
  Music, UI Sound and any sound a Scene must wait for.
- `playback: one-shot` plays only when triggered, by a `trigger-stage-audio` step,
  `noveltea.stages.trigger_audio(stage_id, path)` or `node:trigger_audio()` in a Stage Controller. A retrigger
  restarts it. It takes no `playing` and no `loopRange`.
- `playback: interval` repeats with a random delay from `minIntervalMs` to `maxIntervalMs` (both required), also
  before the first play. It takes no `loopRange`.
- `pitchJitter` (0 to 12 semitones, not on loops) varies the pitch of each play.
- Change `audioSource.gain` (0 to 1) and `audioSource.pitch` (0.25 to 4) at run time with any Stage Parameter
  writer. See `spatial-and-3d.md`. Gain 0 mutes the loop and keeps its position.
- Set `loopRange` to `full` or `{startMs, endMs}` to replace the Asset's `audioLoop` markers.
- Turn a source on or off with a `set-stage-audio-playing` step or `noveltea.stages.set_audio_playing(stage_id, path, value)`,
  and change its range with `set-stage-audio-loop-range` or `noveltea.stages.set_audio_loop_range`. Both are saved. Pass
  `null` in a step or an explicit `nil` in Lua to go back to the authored value. `inherit` selects the Asset's markers.
- To let a Property decide, call `noveltea.stage_presentation.set_audio_playing(path, value)` in a `resolve` hook. It is
  not saved, and a saved override wins over it. A Composition can bind a Boolean input to `audioSource.playing`.
- To choose the clip per mount, bind an Asset input with `allowedKinds: [audio]` to `audioSource.asset`.
- At most 32 playing loops may be mounted at once, muted ones included. One-shots and intervals use the voices that
  loops leave free, and are dropped when there are none.
- `audio.stop` and `audio.seek` do not reach it. A Node that mounts a Composition cannot have one; put it on a
  Node inside.

## Sound of a Stage video

```yaml
visual:
  kind: video
  video: tv-show
  startMs: 0
  endMs: null
  autoplay: true
  speed: 1
  loop: true
  audio: { volume: 0.7, mode: spatial, attenuation: { minDistance: 1, maxDistance: 8 } }
```

- Without `audio` the video is silent. `audio: {}` plays ordinary stereo at full volume.
- `mode: pan` or `mode: spatial` tracks the Node. `attenuation` and `cone` need `spatial`.
- The sound follows the video's own trim, loop, pause, seek and speed controls. It is silent at any speed but 1.
- It uses the Ambience bus, and each audible video counts toward the 32 loops, also while paused.
- For cutscenes, dubs and subtitles use Cinematic Playback. Animation motions stay silent.

## Smooth Voice Ducking

- `VoiceDuckingSettings` (`enabled`, `musicGain`, `ambienceGain`, `attackMs` default `80`,
  `releaseMs` default `350`, `holdMs` default `100`) applies an orthogonal bus-level multiplier on
  `Music` and `Ambience`, independent of player volume sliders and per-track fades.
- Driven by the count of actively playing, unpaused, `duck: true` Voices: `0→1` attacks from the
  current in-flight gain, overlapping voices do not restart attack/hold, and `1→0` holds the
  in-flight gain for `holdMs` before releasing on unscaled audio-engine time.

## Intro-to-loop markers, `startMs`, and `Disposable` `audio.seek`

- Audio `Asset` records declare optional `audioLoop: { startMs, endMs }` (`0 <= startMs < endMs`,
  integer ms). Desired looping cues inherit the resolved localized physical Asset's `audioLoop`
  unless overridden with `loopRange: inherit | full | { startMs, endMs }`.
- Runtime range mismatches emit non-fatal `audio.loop_range_out_of_bounds` and fall back to
  full-file looping. Updating only `loopRange` on a live loop primes off-callback after candidate
  admission and swaps cleanly at the next block boundary.
- `startMs` applies **only** when starting newly created or replaced playback—never on
  re-upsert, Load, Rollback, or locale swap.
- `noveltea.audio.seek(target, timeMs, options)` is strictly `Disposable` and generation-tagged:
  - Looping track at/past `endFrame` → non-fatal `audio.seek_out_of_range`, clamps to `startFrame`.
  - One-shot at/past EOF → non-fatal `audio.seek_clamped_eof`, stops and completes the exact
    `AudioOperationId` (resuming an awaiting `play_and_wait` once).
  - Unrecoverable backend seek error → emits `audio.seek_failed` (cancels awaiting one-shot;
    leaves desired loop at prior valid position).

## Owner-scoped Audio Filters

- Real-time DSP (`high-pass`, `low-pass`, `reverb`) is persisted in desired state keyed by
  `(declaringOwner, target, filterKind)`, targeting either a non-UI bus (`music`, `ambience`,
  `voice`, `sound-effect`—never `ui-sound`) or an owner-qualified desired instance.
- Competing owners arbitrate by precedence (`Dialogue > Scene > CurrentRoom > NamedRoom > Session`,
  topmost active frame breaking same-kind ties) rather than stacking duplicate filters.
- `high-pass`/`low-pass` support `cutoffHz` `[20, 20000]`, `order` `{2, 4}` (wet-to-wet ~`12 ms`
  live crossfade), and `wet` `[0, 1]`. `reverb` provides `roomSize`/`damping`/`wet`/`width`.
- `fadeMs` glides smoothly in-flight; DSP delay lines and ramps are strictly `Disposable` (snapped
  on Skip, zeroed on Load/Rollback). Exposed via Scene `audio-filter`, Dialogue `audio-filter` cues,
  and `noveltea.audio.set_filter` / `clear_filter` / `filter_state` (not Stage Controllers).

## Voice-timed text

- An Audio Asset with `speechSidecar: true` owns `speech/<asset-id>.json`: strict JSON with the recording's
  fingerprint and, per Dialogue Line, Voice Cue and text locale, markers that pair a recording time with a
  displayed position. Do not write fingerprints by hand.
- Run `noveltea speech generate <asset-id>` for a draft, `speech export` / `speech import` to use an outside
  aligner, and `speech validate` to check. Mark corrected markers `locked: true`; later drafts keep them.
- The same file can hold one `visemeTrack` of mouth shapes for the whole recording. Run
  `noveltea speech generate-visemes <asset-id>` for a draft, or `speech import <asset-id> <file> --visemes`. Mark
  corrected keyframes `locked: true`. It goes stale only when the recording changes.
- Editing the words, a `[say]` or the recording makes a track stale: a warning, and the track is left out. Set
  `revealSync: {policy: required}` on the Voice Cue to make that an error, or `off` to ignore timing.

## Unified Speech Signal (`auto | voice | text`)

- Two disposable per-frame signals tagged by speaker `CharacterId` and global `any`:
  - `voiceRms` (`0..1`): tapped pre-user-volume and pre-Voice-filters on active, unpaused,
    `speechSync: true` Voices (`speechSync: false` opts out grunts/barks).
  - `textActivity` (`0..1`): live while `ActiveText` is actively revealing with zero pause and no
    inline `[wait]`.
- In `auto`, an active eligible unpaused Voice takes precedence over `textActivity`. Quiet blocks
  use hangover/release decay; natural Voice EOF hard-stops Character (`voice` mode) or decays
  `speech-reactive` drivers; Load/Rollback/manual stop/scrub reset both immediately to `0`.

## Video: Stage placement vs. shipped Cinematic Playback

NovelTea separates **video-only picture placement** from **synchronized Cinematic Playback** so
placing a looping visual never unexpectedly starts an audio track:

- **Silent Stage Video placement:** A Stage Visual Node may reference a Video Asset directly
  (no wrapper Animation needed). Silent unless it has an `audio` block (see above); silent uses never
  package embedded source audio.
- **Silent Animation video motions:** Use an Animation record when you need reusable named motions
  and timeline markers. Still strictly silent.
- **Explicit Stage playback controls:** Obtain a live handle via
  `noveltea.presentation.stage_playback(...)` to control direct video or raster Animation playback
  at runtime (see [`../reference/lua-api.md`](../reference/lua-api.md)). Scenes use the
  `stage-playback` Event with a `slotId` and node `address`. To control the Current Room's own
  playback with `owner: active-room`, the Scene needs an `inherited` Stage: `staged-room` mounts a
  separate copy and hides the Room's. Only playback explicitly
  controlled by Scene or Lua persists across Save/Load/Rollback; ambient autoplay may restart and
  Lua handles must be re-acquired after Hydration.
- **Waiting:** A `stage-playback` command, a `wait` Event with `waitKind: "playback"`, and Lua
  `wait_for_*` can wait for completion (looping off), a loop (looping on), a position, or a named
  marker. The outcome is `completed`, `skipped`, `stopped`, `replaced`, `cancelled` or `failed`; a
  Scene continues after all of them. A command that would make a wait impossible is refused.
- **Callbacks:** `:on(event, callback)` must not yield and is never saved.
- **Shipped synchronized Cinematic Playback:**
  - **Prepared media:** Video pictures stay video-only (`opaque.webm` + optional `alpha.webp`).
    Only Video Assets used cinematically (Scene `play-video` or Lua cinematic playback) or by an
    audible Stage video extract a separate 48 kHz stereo FLAC (`cinematicAudio`) and optional canonical `cinematicSubtitles`
    (`.srt`/`.vtt` imported as `kind: text` Assets linked via `videoSubtitles: [{ locale, asset }]`,
    resolved independently via locale fallback). Silent-only Video Assets fail packaging if
    unexpected cinematic audio or subtitles appear.
  - **Sync & drift policy:** Active audible unmuted `1.0×` playback uses the **audio master clock**
    (deadband `<= 15 ms`, soft slew `(15, 80] ms`, hard resync `> 80 ms` without rewinding video).
    Silent, muted, paused, or non-`1.0×` playback uses the gameplay clock (non-`1.0×` mutes/pauses
    audio and re-seeks on return to `1.0×`). On Web, blocked autoplay holds video and audio cleanly
    until a user gesture unlocks `AudioContext`.
  - **Authoring & Lua API:** Scene Event `play-video` defaults to `owner: "invocation"`,
    `waitForCompletion: true`, `audioSource: "embedded"`, `volume: 1`, `muted: false`,
    `backgroundAudioMix: "pause"`. Lua exposes `noveltea.presentation.play_video`,
    `play_video_and_wait` (returning `(ok, err, outcome)`; `outcome` is a wait outcome from above, or
    `"started"` with `wait = false`), `set_video_volume`, and `set_video_muted`.
  - **Overlapping movies:** Several movies may play at once, including the same Video Asset. `order`
    (default `0`) draws higher values in front; equal values put the later start in front. `owner`
    decides when a movie stops: Scene `"invocation"` (default), `"active-room"` or
    `"runtime-session"`; Lua `"scene"` (default), `"current-room"`, `"room"` or `"session"`. A skip
    addresses only the foremost movie with `allowPlayerControls: true` (Lua
    `allow_player_controls`), and its skip policy is final. Set it to `false` for a background movie.
  - **Controlling a movie:** The Scene `video-playback` Event names an earlier `play-video` Event by
    `eventId`. Lua uses the handle from `noveltea.presentation.video_playback(...)`. Both offer the
    Stage playback commands, plus volume and mute.
  - **Background audio mixing:** Precedence across concurrent cinematics is
    **`Pause > Duck > Continue`**. Holds are released on completion, cancel, owner teardown, or
    failure; `reset()` restores gains immediately.
  - **Checkpoints & failure recovery:** Blocking `play-video` holds a `CausalBarrier` (deferring
    saves until the next checkpoint boundary; restoring the prior checkpoint replays the cinematic).
    With `waitForCompletion: false` (Lua `wait = false`) the movie plays behind dialogue, saves work
    normally, and Load or Rollback resumes it with its position, range, speed, loop, volume, mute,
    placement, and subtitles. Lua handles and `:on` callbacks are not saved: call
    `noveltea.presentation.video_playback(...)` and register them again after a restore.
    Missing media or decode/audio failures emit a `Warning` diagnostic and resolve cleanly without
    stranding Flow.
  - **Scope note:** Only the shipped silent placement, explicit Stage playback, and synchronized
    Cinematic Playback features described above are supported; do not invent unshipped video
    editing, multi-track compositing, or alternate playback APIs.
