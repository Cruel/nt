# Voice Playback, Prepared Speech Tracks and Dialogue Reveal Authority

**Accepted design, 2026-12-30.** Implemented, except that waveform scrubbing does not yet drive a
rendered focused preview (#1107). Certification in #1063 stays open on that gate.

A player can hear Japanese while reading English, reveal the whole sentence on the first click,
or interrupt the speaker halfway through a word. One playback clock can keep the performance
together, but the position of a sound device cannot tell us which Dialogue Cues have already run.

## One recording, one set of prepared tracks

The concrete Audio Asset selected by [locale resolution](../engine/ASSET.md#localized-variants)
owns one optional speech sidecar. Locales that resolve to that same Asset share its tracks.
The editable Project stores strict JSON at `speech/<physical-audio-asset-id>.json`. Host preparation
writes a bounded binary container at `assets/.prepared-audio/<physical-audio-asset-id>/speech.ntsp`
in the [runtime package](../runtime/PACKAGE_EXPORT.md). This keeps the association stable when
preparation transcodes the recording or changes its filename. The source JSON and analysis
caches stay out of the player.

One recording can serve several Lines. Each Reveal Timing Track identifies the Dialogue, Line,
Voice Cue and text locale. Check the source recording fingerprint independently of the display
and spoken text fingerprints for the aligned span. A change of typeface preserves timing, while
a change of pronunciation can invalidate it even when the displayed words are identical.
Keep stale data editable and omit stale tracks from preparation. Reject malformed data.

The default `auto` policy uses matching timing when available. Authors can opt out with `off`
or use `required` to fail validation for missing or stale timing on intended language pairs.
A player can still choose a different voice language. Use markup pacing if the selected pair
has no matching track or the player disables synchronized reveal.

Use a validated directory of typed sections sharing an absolute recording timeline in integer
milliseconds. Reveal markers pair those times with displayed grapheme boundaries. A future
viseme section can follow the recording even when no text matches. Future Expression weight
curves can use the same timeline without embedding performance data in prose. Manual edits,
the non-ML timing generator and external imports all feed the same host preparation path.
The generator estimates speech onsets and silence and apportions graphemes between locked
markers, so regeneration preserves manual corrections. Players consume validated prepared
data only and contain no ML. Any future host analysis of emotional delivery must map its
results to Character Expressions before playback, keeping emotion labels out of the runtime.

## Editing a shared recording

Authors can adjust timing from several Lines and from the Audio Asset Editor. Giving each tab
its own copy could let one editor overwrite another's timing changes. Give the
concrete Audio Asset one dedicated [Save unit](../editor/project/PROJECT_SAVE_UNITS_AND_RECOVERY.md),
`speech:<physical-audio-asset-id>`, for all tracks in its Speech Sidecar. All views share the native
Project Session's working values, dirty state, recovery and conflicts. The last view of unsaved
work follows the usual close policy.

Save follows focus. A waveform marker edit saves with the Speech Sidecar, prose and source cue
placements with the Dialogue, and translated placements with Localization. A gesture changing
several owners forms one atomic group, as does creating a sidecar with its Asset declaration.
Saving one member saves the whole group. Unrelated edits remain unsaved.

Treat track identities as references. A [structural rename](../editor/project/PROJECT_STRUCTURAL_COMMAND_PERSISTENCE.md)
of an Audio Asset moves its sidecar. A Dialogue rename rewrites matching `revealTimingTracks`
across recordings. Both commit immediately with their dependent changes in one journaled
transaction. Add a dedicated Voice Cue rename operation. Like a Line segment rename, it is
an ordinary undoable edit. Rewrite the matching track references across all affected sidecars
and group them with the Dialogue and affected localized placements for atomic Save.
Editor and supported CLI renames use the same reference rules. Undo and Redo preserve the
group. Renames leave fingerprints, markers and locks intact. Report broken references after
manual edits without guessing a new identity.

## One playhead per playback occurrence

The audio adapter supplies the Voice Playhead for the exact playback occurrence and physical
recording. Speaker-level loudness can combine several sounds and cannot identify the reading
that drives a Line. Reveal, temporary Expression spans and later mouth animation can sample
the same playhead without independently estimating elapsed time.

Start a Voice Cue when reveal reaches its start, including at the start of the Line. Waiting for
a synchronized Voice to finish gates completion of the Line. Blocking cue traversal instead would
delay every mid-sentence cue until the recording ended. Serialize consecutive synchronized
recordings so revealing the whole Line at once cannot start two readings over each other.
Manual Continue can stop the remaining recordings when none requires completion. The player's
`autoWaitForVoice` preference governs Auto-Advance separately.

## Cue placement and performance

Keep semantic payloads in structured `cues` and their translated placements in Localization.
This revises [the earlier cue editing decision](0014-canonical-sparse-yaml-and-inline-text-icons.md).
Retire the editor's inline semantic tokens. Authors select a point or highlight a phrase directly.
Logical displayed grapheme boundaries keep formatting and pronunciation edits from shifting
unrelated cues. A point has a start and order, both zero by default. A span adds an exclusive end.
An icon counts once and a Message argument is indivisible during authoring.

Only Voice and speaker Expression cues take spans. A single eligible line-start Voice covers
the Line by default. The ActiveText-only `[say="…"]…[/say]` substitutes spoken text while
preserving the displayed phrase and its mapping to the recording. Plain text stays literal.
Translations may move temporary Expression spans independently while retaining point event
order and the sequence of non-overlapping Voice spans.

Each Character Presentation has one selected Expression and an intensity from zero to one,
defaulting to one. Its definition can combine several model contributions. Apply continuous
weights before final VRM binary evaluation. Discrete layered art switches at half intensity.
Temporary spans on the same speaker channel cannot overlap. Entry and exit can have different
durations and share one easing curve. Transition progress stays disposable.

## Dialogue owns what has happened

Live playback can propose reveal progress. The Runtime Session accepts monotonic progress for
the current Line occurrence and crosses ordered events once. Translations preserve that order.
Seeking backward cannot undo a mutation. A Line Interrupt abandons pending cues, while Semantic
Skip settles required state in order. Replay uses accepted semantic inputs and recorded audio
outcomes, independently of live mixer timing.

A temporary Expression span can move with a translated phrase. It overlays the current durable
Expression while active, so a click ahead can reveal the text and commit a later point cue while
the face still follows the recording. Ending the override exposes the latest baseline. Restoring
a snapshot of the old Expression would erase intervening changes. When the associated recording
ends or no matching timing is available, evaluate spans at the logical reveal position.

Passive Save leaves playback and transitions alone. Load and Rollback reconstruct from the
logical Dialogue position and durable presentation at an eligible checkpoint. Decoder position,
live handles and smoothing history stay disposable. Scrubbing samples the requested position
without dispatching events. Gameplay pause freezes text progression even when the Voice follows
an unscaled clock. A hard text stop holds reveal while the recording continues. On release,
catch up only as far as the next barrier. Instant reveal and click-ahead leave the associated
performance running. An active Voice on the Line suppresses speech blips for its duration,
including a bark excluded from speech animation. Never replay missed blips.

## Interrupts belong to the Dialogue invocation

An Input Action, the fixed Dialogue Layout's interrupt action and connected signals from live
Gameplay or Inventory Layouts enter the same Line Interrupt. Validate the exact source, foreground
Line occurrence, input authority and typed payload before admission. Evaluate ordered routes from
Line to Sequence to Dialogue. A route may dismiss its originating picker on acceptance
(`dismissSource`, default false). Hiding a built-in control leaves other declared sources active.

An interrupt or explicit Previous or Next abandons the Line. Keep committed cues, the visit and
any Text Log entry. Stop its Voice, remove temporary spans and discard remaining cues, Line
effects and completion autosave. Even a fully revealed abandoned Line earns no seen credit.
Rollback targets the original eligible wait before playback, while Statement Navigation creates
a fresh visit. Normal Continue can still reach the Sequence's Next edge.

A Choice inside a response can decide whether to return or leave permanently. The Dialogue
invocation therefore retains up to eight Interrupt Continuations, each identifying a stable
return position. `return-from-interrupt` consumes the innermost one, starts at `current-line`
or `next-line`, and checks Conditions and `showOnce` again. If no Line qualifies, follow ordinary
Sequence completion. Only explicit navigation may wrap. Reject a return with no continuation
and diagnose statically provable cases during validation.

Choice and Next edges and Redirect blocks use `interruptContinuations`. The default `preserve`
keeps the stack. Use `discard-current` to leave the innermost branch without returning, or
`discard-all` to leave the whole conversation branch so a later return cannot revive it.
Apply the discard only when the transfer commits after successful effects. Child Scene calls
and Dialogue Handoff retain the stack. Load and Rollback restore it with its owning frame.
Terminating or discarding the invocation clears it.

These choices build on [player playback and Rollback](0011-player-profile-rollback-and-vn-player-loop.md),
the [audio playback contract](../runtime/AUDIO_PLAYBACK.md) and
[ActiveText playback](../rendering/ACTIVE_TEXT.md).
