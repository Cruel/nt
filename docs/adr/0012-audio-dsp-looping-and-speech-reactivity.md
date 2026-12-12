# Owner-Scoped Audio DSP Filters, Intro-to-Loop Markers, Seeking, and Unified Speech Signals

Status: accepted (2026-12-11, Phase 5B V2 certification #776; certified implementation `71cbab7f7`). See the [certification ledger](../architecture/certifications/spatial-phase5b-certification.md). Follows Phase 5A ADR `0011`; Phase 5C Fixture G remains a separate convergence gate.

## Decision

Establish four durable Phase 5B architectural boundaries over NovelTea's `miniaudio` audio stack,
`Desired Presentation State`, `ActiveTextPlayback`, and `Stage` `Reactive Driver`s without violating
`MODULE_BOUNDARY_POLICY.md`, `CXX_RUNTIME_DEPENDENCY_POLICY.md`, `SCHEMA_VERSION_POLICY.md`, or
six-axis runtime invariance (ADR `0003`):

1. **Owner-Scoped `Audio Filter` DSP, Fixed `HPF → LPF → Reverb` Chain, Live Order Crossfading & Isolated `UiSound` Bus:**
   - Model real-time audio DSP (`high-pass`, `low-pass`, `reverb`) as owner-scoped
     **`Audio Filter`** records in `Desired Presentation State` and Save File Format V1 (parallel
     to `Postprocess Effect`), keyed by `(declaringOwner, target, filterKind)` where `target` is
     either an **`Audio Purpose` bus** (`music`, `ambience`, `voice`, `sound-effect` — explicitly
     forbidding `ui-sound`) or an owner-qualified **`DesiredAudioInstanceId`**
     (`{ instanceOwner, instanceId }`). A declaring owner (e.g., a Scene) may attach a filter to an
     instance owned by another owner (e.g., a Session-owned radio loop); when the declaring owner
     ends, the instance continues playing under the next-highest active owner's filter or dry audio.
   - Isolate `AudioPurpose::UiSound` onto its own `ma_sound_group` whose player volume tracks
     `RuntimeAudioVolumes::sfx` (ADR `0011`) so `sound-effect` DSP filters never muffle Shell/UI
     feedback.
   - Fix the audio signal-path order unambiguously:
     `Source/Instance DSP Chain (HPF → LPF → Reverb) → Bus DSP Chain (HPF → LPF → Reverb) → Smooth Bus Ducking → Bus User Volume → Master Volume`.
   - Realize each `HPF → LPF → Reverb` chain with zero-CPU inactive bypass and zero audio-thread
     heap allocations:
     - `high-pass` / `low-pass`: `cutoffHz` in `[20, 20000]`, `order` in `{2, 4}` (default `2`),
       `wet` in `[0, 1]` (default `1.0`). Because pinned `miniaudio` 0.11.25 rejects live order
       changes inside `ma_lpf_reinit` / `ma_hpf_reinit`, each HPF/LPF stage pre-initializes both an
       order-2 and an order-4 filter instance at fixed cost and performs a **parallel wet-to-wet
       crossfade** over ~`12 ms` when `order` changes live (never dipping through dry), distinct
       from ~`12 ms` wet↔dry engage/disengage crossfades.
     - `reverb`: compact, self-contained deterministic Schroeder/Freeverb `ma_node_base` inside
       `engine/src/audio/miniaudio/` (zero new third-party dependencies, pre-allocated sample-rate
       delay lines, denormal-flushed), `roomSize`/`damping`/`wet`/`width` in `[0, 1]`.
   - Arbitrate competing active owners targeting the same `(target, filterKind)` by **owner
     precedence** (`Dialogue > Scene > CurrentRoom > NamedRoom > Session`, breaking same-kind active
     Flow ties by topmost stack frame; detached flows never outrank active foreground frames) rather
     than stacking duplicate filters in series. Active owner eligibility reuses
     `SessionState::presentation_owner_is_active()`.
   - Authorable `fadeMs` (`[0, 30000]`, default `0`) glides active parameters smoothly (logarithmic
     cutoff glide, linear `wet` and reverb parameter glide, uninterrupted reversal from current
     in-flight value, and on `clear_filter`/`remove` glides smoothly to the next-highest active
     owner's parameters or to dry if none remain) without rewiring the node graph. DSP delay lines,
     filter histories, and ramps are strictly **`Disposable`**: `Skip` snaps ramps immediately, and
     Save/Load or Rollback reconstructs effective desired filters directly at target parameters with
     zeroed delay lines. Failed candidates or canceled Hydration leave previously published audio
     state untouched.
   - Expose `Audio Filter` authoring through Scene steps (`audio-filter`), Dialogue cues
     (`audio-filter` scoped to `DialoguePresentationOwner`), and Gameplay/Layout Lua
     (`noveltea.audio.set_filter`, `clear_filter`, and `filter_state(target, kind_or_nil, options)`
     supporting single-kind or full-table queries and `"effective"` vs. `"owner"` scope), while
     keeping `Stage Controller` Lua strictly on disposable `ctx:play_sfx` (ADR `0010`).

2. **Orthogonal Smooth Bus-Level Voice Ducking:**
   - Extend `VoiceDuckingSettings` (`enabled`, `musicGain`, `ambienceGain`) with `attackMs`
     (default `80`, `[0, 5000]`), `releaseMs` (default `350`, `[0, 10000]`), and `holdMs`
     (default `100`, `[0, 5000]`), realized as a dedicated smoothed bus-level multiplier on `Music`
     and `Ambience` strictly orthogonal to Phase 5A's `AudioSystem::set_bus_volume()` player
     sliders, per-track `gain`, and active track fade-ins/fade-outs.
   - Drive ducking from its own **actively playing (unpaused) and `duck == true`** aggregate
     qualifying-Voice count — distinct from `MiniaudioBackend::voice_active()` (which retains paused
     voices for causal completion):
     - **`0 → 1` transition:** starts attack from the current in-flight gain toward the ducked
       target over `attackMs` (canceling any active `holdMs` or `releaseMs`).
     - **`1 → 2` / `2 → 1` transitions:** never restart attack or trigger hold while at least one
       qualifying Voice remains playing.
     - **`1 → 0` transition (pause or completion of last qualifying Voice):** captures and holds the
       **current in-flight gain** (even if mid-attack) for `holdMs`, then ramps smoothly back to
       `1.0` over `releaseMs`.
     - Run `holdMs` and `releaseMs` on **unscaled audio-engine time** (freezing only when
       `AudioSystem::pause()` pauses the engine). Even at `attackMs == 0` or `releaseMs == 0`, apply
       a short bounded internal de-click ramp (~`5 ms`) so transitions never click.

3. **Continuous Streamed Intro-to-Loop Markers (`audioLoop`), `startMs` & Generation-Tagged `Disposable` `audio.seek`:**
   - Store canonical intro-to-loop defaults as optional `audioLoop: { startMs, endMs }` on audio
     `Asset` records (`records/assets/<id>.yaml`, compiled onto `AssetResource`; `null`/absent for
     non-audio or full-file looping). Authoring/compile validation checks static invariants
     (`0 <= startMs < endMs`, integer ms, and bounds against `preview.durationSeconds` when
     present) without decoding audio binaries during `noveltea validate` (`ASSET.md`).
   - Desired looping cues (`AudioCueInstruction` with `lifetime: desired-loop`, `audio.set_loop`,
     `audio.set_music`) inherit the resolved physical `AssetResource`'s `audioLoop` (including
     localized physical audio realizations) unless overridden per cue (`loopRange: inherit | full |
     { startMs, endMs }`, persisted as canonical nullable `loopRange` on `SavedDesiredAudio` in Save
     File Format V1).
   - **Continuous streamed wrap & post-admission live range updates (pinned `miniaudio` 0.11.25):**
     Because `ma_resource_manager` resamples both decoded and streamed sources to 48 kHz and
     `ma_resource_manager_data_source` with `STREAM` produces short `MA_BUSY` reads at custom loop
     boundaries while async seek jobs run, custom streamed looping uses a bounded continuous looping
     data-source realization (e.g., an off-callback-primed loop-head overlap buffer / custom looping
     `ma_data_source` over NovelTea's seekable VFS source) delivering uninterrupted PCM across first
     and subsequent wraps within bounded memory and audio-callback work. Convert whole milliseconds
     against the data source's actual output sample rate (`llround(ms * sampleRate / 1000.0)`) into
     a half-open frame interval `[startFrame, endFrame)` with `0 <= startFrame < endFrame <=
     totalFrames`; runtime range mismatches against decoded duration emit non-fatal
     `audio.loop_range_out_of_bounds` and fall back cleanly to full-file looping. Updating only
     `loopRange` on an active desired track begins off-callback priming **only after candidate
     publication admission** (so rejected candidates never emit premature wraps), continues playing
     cleanly on the prior resident bounds while a distant unbuffered target primes, and swaps
     atomically at the next block boundary (wrapping to `newStartFrame` if cursor `>= newEndFrame`).
   - **Locale cursor continuity:** When locale replacement swaps the physical audio Asset, project
     normalized playback progress onto the new physical Asset's duration and clamp inside
     `[0, newEndFrame)` (placing a looping cursor at `newStartFrame` if the projection lands at or
     beyond `newEndFrame`).
   - **Declarative `startMs` vs. generation-tagged `Disposable` `audio.seek`:**
     - `startMs` applies **only** when starting a newly created or replaced playback — never on
       same-track re-upsert, Save/Load, Rollback, or locale replacement.
     - `noveltea.audio.seek(target, timeMs, options)` addresses an owner-qualified desired instance
       (`{ instance = id, owner = ... }` or `"background-music"` defaulting to `session`; absent
       instance fails closed) or transient `(purpose, owner)` scope matching **both** active
       non-stopping voices **and** `PendingPreparation` operations keyed by `AudioOperationId`
       (queued pending seek supersedes authored `startMs` and drops cleanly on cancel/replacement;
       Lua returns accepted match count `{ ok = true, matched = N }`, where `0` is a clean no-op).
     - Negative or non-finite offsets fail closed. Because pinned `ma_sound_seek_to_pcm_frame()`
       queues asynchronously and ignores backend seek errors, seeking executes as a typed
       generation-tagged operation with **distinct causal outcomes**:
       - Looping track at/past `endFrame` (or EOF): emits non-fatal `audio.seek_out_of_range` and
         clamps to `startFrame`.
       - One-shot track at/past physical EOF: emits non-fatal `audio.seek_clamped_eof`, stops
         playback, and **completes** the exact `AudioOperationId` via `CompleteAudioInput` (resuming
         an awaiting `play_and_wait` Lua invocation **exactly once**; rejecting stale completions).
       - Unrecoverable backend seek failure: emits `audio.seek_failed` — **cancels** an awaiting
         one-shot Lua invocation with that typed diagnostic (preserving completion vs. cancellation
         in `LUA_RUNTIME.md`), terminates non-awaited one-shots cleanly, and leaves a desired loop
         at its prior valid position.
   - **Electron Waveform Scrubber (Prospective Decoded PCM Budget):** Deliver authorized audio bytes
     via a bounded main-process IPC seam reusing the `project-original-asset` trust boundary
     (keeping `editor/index.html` CSP `connect-src` strict). Compute `estimatedPcmBytes =
     ceil(durationSeconds * audioContextSampleRate) * channels * 4` from container
     metadata, rounding up whole PCM frames, before decode against a **global renderer-wide `128 MiB` Float32 PCM reservation
     budget** (~5m 50s @ 48 kHz stereo; `maxConcurrentDecodes = 1` globally across open tabs). Refuse
     `decodeAudioData()` whenever `durationSeconds` or `channels` is unknown/unavailable or the
     prospective budget would be exceeded (closing compressed-size loopholes such as an
     unknown-duration 66 KiB FLAC expanding to 132 MiB PCM). A container's reported extent is
     only a preliminary reservation: the existing private FFmpeg tool must stream complete
     Float32 output at the requested sample rate and channel count under that byte ceiling.
     Reject excess, failed or incomplete output before IPC delivery; Web Audio receives only
     a canonical exact-length PCM WAV, never an unverified compressed container. This also
     closes the case of a nonzero but understated FLAC sample count. Hold reservations until in-flight
     `decodeAudioData()` promises settle, cache only compact peak arrays in a bounded LRU, and
     release `AudioBuffer`s on settle/Asset switch/tab close. Distinguish two fallback tiers:
     `<= 128 MiB` encoded (`PROJECT_ORIGINAL_ASSET_MAX_BYTES`) falls back to numeric inputs +
     `<audio>` playback; `> 128 MiB` encoded falls back to numeric inputs + playback-unavailable
     notice. Treat Web Audio `"Test Loop"` strictly as an authoring preview.

4. **Unified Speaker-Attributed `Speech Signal` (`auto | voice | text`) Keeping `noveltea_domain` Audio-Free:**
   - Sample two strictly `Disposable` per-frame host signals tagged by optional speaker
     `CharacterId` plus global `any`:
     1. **`voiceRms` (`0..1`):** Lock-free `std::atomic<float>` block RMS tapped **pre-user-bus-volume
        and pre-Voice-filters** on active, unpaused `AudioPurpose::Voice` voices (`speechSync: true`
        default; `speechSync: false` opt-out for brief grunt/bark Voice cues so animation tracks the
        full line text).
        The miniaudio meter decorates the PCM data source rather than the sound or bus node,
        preserving the source's playback ownership and keeping gain and DSP downstream of the
        measurement. Owner-side reads distinguish an ineligible voice from an eligible quiet block;
        the latter publishes a level of zero rather than an absent sample.
     2. **`textActivity` (`0..1`):** Derived from `ActiveTextPresenter`'s live
        `ActiveTextPlaybackState` for the active line's speaker — active (with bounded deterministic
        cadence) only while `phase == Revealing` with `pause_remaining == 0` and `!inline_wait`,
        dropping immediately to `0.0` on `[pause]`, `[pause lock]`, punctuation micro-pauses,
        `[wait]`, instant-reveal completion, `AwaitingContinue`, or gameplay pause.
     The host collects eligible Voice samples and the ActiveText sample into a disposable frame,
     retaining the maximum Voice RMS independently for each speaker and for `any`. Hard-reset
     marks are scoped to the affected speaker and `any`; a session reset marks all speakers.
     The Stage presentation consumes this frame after input picking, without retaining audio
     handles in domain state or changing occurrence identity.
   - **Unambiguous precedence, EOF & pause policy:**
     - **Priority in `auto`:** An active, unpaused, `speechSync: true` Voice takes priority over
       `textActivity` even past `[wait]` or final glyph / instant reveal. `[pause]`/`[wait]`/
       completion gating applies strictly when resolved to `text`.
     - **Quiet block vs. natural EOF vs. hard reset:** During a still-playing Voice, a quiet block
       below threshold uses ~`120 ms` hangover on Character (`releaseMs` decay on driver). On
       **natural Voice EOF**, `auto` switches immediately to another active eligible Voice or live
       `textActivity` if revealing; otherwise (and in `voice`-only mode), **Character** executes an
       immediate hard stop (zero hangover → `blink`/idle) while **`speech-reactive` driver** decays
       smoothly to `0` via `releaseMs`. Manual stop, Voice/line replacement, unmount, Restore,
       Rollback, static scrub, and focused render reset **both** consumers immediately to `0`
       without invalidating Character or Stage Node `StageOccurrenceId`s.
     - **Individual Voice pause vs. gameplay pause:** Pausing an individual Voice excludes only that
       Voice from RMS immediately (so global `any` still reads other unpaused eligible speakers;
       for that speaker, `voice` stops on Character / decays via `releaseMs` on driver, and `auto`
       falls back to live `textActivity` if revealing). On **gameplay pause**, `Character` `always`
       stays tied strictly to `actor.speaking` (neutral only on scrub/focused render); `auto`/
       `voice`/`text` freeze sprite track progression; `gameplay`-clock `speech-reactive` drivers
       freeze/hold filter state across pause (`dt == 0`, resuming cleanly from retained state),
       while `unscaled`-clock drivers keep stepping against unpaused `unscaled`-policy Voices
       (`textActivity == 0` while gameplay is paused).
   - Feed the resolved `Speech Signal` into `CharacterAutomaticSpeaking` (`syncMode: auto | voice |
     text | always`, default `auto`; `voiceThreshold`, default `0.04`) and `speech-reactive`
     `Reactive Driver` (`source`, `speaker`, `threshold`, `gain`, `attackMs`, `releaseMs`,
     `amplitude`, strictly post-picking, zero-alloc, neutral `0` on scrub/focused render) while
     keeping `noveltea_domain` strictly audio-free.

## Considered Options

- **Using `ma_resource_manager_data_source` `STREAM` directly with `ma_data_source_set_loop_point_in_pcm_frames()` vs. a continuous streamed loop data source:**
  A device-free probe against pinned `miniaudio` 0.11.25 proved `STREAM` sources return short reads
  (`MA_BUSY`) and zero frames at custom loop boundaries while async seek jobs run, even when
  preconfigured before initial page fill. Wrapping seekable VFS streams in a bounded continuous
  looping data source eliminates wrap glitches deterministically.
- **Pre-initializing dual order-2/order-4 HPF/LPF filters (wet-to-wet crossfade) vs. dropping `order: 4`:**
  Pinned `miniaudio` rejects order changes in `ma_lpf_reinit` / `ma_hpf_reinit`. Holding fixed
  order-2 and order-4 instances per stage and crossfading wet outputs over ~`12 ms` preserves
  musical 12/24 dB slope control with zero audio-thread heap allocations and no dry dip.
- **Encoded-size pre-cap for unknown-duration files vs. requiring trustworthy pre-decode metadata:**
  A 66 KiB FLAC with unset `STREAMINFO` total-samples decoded to `131.8 MiB` Float32 PCM in FFmpeg,
  proving an encoded-size cap cannot enforce a decoded PCM budget. Refusing `decodeAudioData()`
  whenever duration/channels are unknown or exceed the global `128 MiB` PCM reservation keeps
  renderer memory strictly bounded.
- **Tapping Voice RMS post-mix vs. pre-user-volume and pre-Voice-filters:**
  Post-mix RMS breaks lip-sync when a player lowers Voice volume in Settings or adds long cave
  reverb; pre-volume/pre-filter per-voice RMS stays consistent across player mix and scene DSP.

## Consequences

- `save-file` V1 extends atomically under `SCHEMA_VERSION_POLICY.md` with canonical required
  `desiredAudioFilters` (empty `[]` when unused) and canonical nullable `loopRange` on
  `SavedDesiredAudio` (never serializing `startMs` or playhead cursors). Both native and TypeScript
  `compiled_project_save_contract()` projections omit default Phase 5B values (`audioLoop: null`,
  default ducking timings `80/350/100`, default speaking `syncMode: "auto"` / `voiceThreshold: 0.04`,
  absent `speech-reactive`) so existing projects retain bit-identical `sc2:` hashes.
- `#769` owns the reusable `noDevice` PCM render + deterministic job-pump test seam and gates
  Wave 2 (`#770`, `#771`, `#772`), which run in parallel under an explicit disjoint cue-field
  integration protocol (`#770` = `speaker`/`speechSync`, `#771` = `duck`, `#772` = `startMs`/
  `loopRange`, with combined schema/round-trip/`sc2:` verification on merge).
- Phase 5B V2 certification (`#776`) proves all six ADR `0003` invariance axes across a minimal
  synthetic joint fixture (pinning the integrated Phase 5A `#763` Rollback revision), pairs `#653`
  2D parity with a separate device-free audio-enabled idle-DSP probe, and extends
  `scripts/web-audio-smoke.mjs` to exercise active DSP, ducking, and RMS metering under Emscripten.
- Phase 5C (Canonical Sparse Dialogue/Scene YAML & Reference Fixture G) inherits the finalized
  Phase 5B Scene/Dialogue audio cue and filter schemas for one clean sparse-YAML pass.
