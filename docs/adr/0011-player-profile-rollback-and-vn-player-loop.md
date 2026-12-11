# Multi-Profile Isolation, In-Memory Rollback, Dialogue Windows, and VN Player Loop Contracts

Status: accepted (2026-12-11, Phase 5A V2 certification #767; certified implementation `68903b2b9`). See the [certification ledger](../architecture/certifications/spatial-phase5a-certification.md). Follows Phase 4 Stage Controllers & Activities in ADR `0010`.

## Decision

Establish five durable Phase 5A architectural boundaries that complete NovelTea's commercial
visual-novel player loop without compromising `MODULE_BOUNDARY_POLICY.md`, `SCHEMA_VERSION_POLICY.md`,
six-axis runtime invariance (ADR `0003`), or strict `sc2:` Save Contract isolation:

1. **Multi-Profile Storage Isolation (`Player Profile`), Atomic Switch Generation & Transaction-Bound Profile Writes:**
   - Partition per-project player persistence beneath the existing platform storage root
     (`SDL_GetPrefPath` on Desktop/Android, `/persist/<namespace>` IDBFS on Web, plus an in-memory
     store for headless tests and Editor Preview) into isolated **`Player Profile`** directories
     indexed by `profiles.json` (`<root>/profiles/<profileId>/{settings.json, profile.json, saves/}`).
     Register **Player Profile Registry Format (V1)** and **Player Profile State Format (V1)** as
     independent compatibility boundaries in `cmake/schema_version_policy/contracts.tsv` alongside
     **Runtime User Settings Format (V1)**.
   - Creating a new Player Profile starts with empty save slots, zero seen history, zero unlocks,
     and fresh settings—with an optional copy-settings action from an existing profile—while a
     default profile is created transparently on first launch so games that never expose a profile
     switcher work with zero friction.
   - **Atomic profile switch & deletion ownership:** Profile switching is allowed directly from
     Title or during active gameplay only after explicit Shell confirmation (canceling leaves the
     current profile, live session, and Rollback buffer untouched). Switching advances a monotonic
     `ProfileGeneration` token at one atomic commit point: it prepares/validates the target profile
     first (leaving the old profile and session intact if loading fails), tears down the running
     `RunningGame` / `RuntimeCheckpointService` / Rollback buffer, invalidates any pending deferred
     autosaves and in-flight thumbnail captures tagged with the old generation so late completions
     are dropped, swaps active `TypedSaveSlotStore`, `RuntimeUserSettings`, and `PlayerProfileState`
     together, and re-applies scales, volumes, locales, and keybinds. Deleting the active profile
     is permitted only after confirmation from Title (switching to another existing profile or
     auto-creating a fresh default if deleting the last remaining profile), publishing the
     replacement `profiles.json` **before** removing the old active profile directory so a failed
     registry write cannot destroy the old profile. If `profiles.json` is corrupted, back it up and
     rebuild the registry by scanning intact `profiles/<id>/` subdirectories (assigning fallback
     display labels `"Profile <id>"` and selecting the lexicographically first recovered ID as
     active) before falling back to a fresh default profile; backup or publication failure leaves
     active state unchanged and emits a structured diagnostic.
   - **Strict V1 wire cutover vs. valid-document reconciliation:** Replace `RuntimeUserSettings` V1
     in **one atomic cutover** covering UI/text scales, 5 audio bus volumes, playback preferences
     (`textRevealSpeed`, `autoAdvanceDelayMs`, `autoWaitForVoice`, `skipUnseen`,
     `skipAfterChoices`, `touchGesturesEnabled`), active `textLocale`, independent `voiceLocale`,
     and the typed override-only `inputBindings` map (canonical empty `{}`; populated example:
     `{"rollback": {"keyboard": ["page_up", "wheel_up"], "gamepad": ["gamepad_l1"]}, "auto_advance": {"keyboard": [], "gamepad": null}}`,
     where an omitted action key inherits defaults for both devices, `null`/omitted device field
     inherits that device's default, `[]` explicitly unbinds that device, and 1–2 unique
     `StageControllerKey` / `"wheel_up"` / `"wheel_down"` tokens override it). Under
     `SCHEMA_VERSION_POLICY.md`, obsolete 2-field `{ uiScale, textScale }` documents and malformed
     or unreadable files are strictly rejected, backed up with a structured diagnostic, and reset
     cleanly to defaults; if backing up an unreadable `settings.json` fails, initialize canonical
     defaults in memory with a diagnostic and do not overwrite the unreadable file until an
     explicit user save succeeds. Separately, **valid current-V1** `settings.json` and
     `profile.json` documents tolerate additive Project patches by seeding defaults for newly
     declared unlocks, profile properties, and custom actions while safely ignoring retired
     declaration IDs.
   - **Transaction-bound durable profile writes, post-publication durability & Replay isolation:**
     Keep `PlayerProfileState` (seen-content ledger + Project-declared typed **Unlocks** and
     **Profile Properties**) and `RuntimeUserSettings` strictly outside `SessionState` and `sc2:`
     Save Contracts. During a `RuntimeSession` dispatch or candidate transaction, reads observe
     candidate-local uncommitted profile writes, and those writes flush durably to the active
     profile store **only after** the transaction and candidate publication succeed (zero leaked
     profile writes on failed candidates, rejected transactions, or Hydration). Gameplay Commands,
     Gameplay Lua, and accepted Layout Lua may write profile state; Pure Script Contexts and
     `StageControllerActivity` remain read-only. If a post-publication disk flush fails, the
     accepted profile batch stays authoritative in memory (consistent with the published branch)
     and marks `pending_durable_flush = true` with a structured diagnostic; subsequent accepted
     commits, explicit retry, profile switch, or shutdown retry an atomic full-snapshot flush
     (`temp + rename`), aborting a profile switch if flush still fails and emitting a
     durability-loss diagnostic on shutdown failure. On Web (IDBFS), durable save, profile, and
     settings writes trigger dirty-tracked, coalesced outbound `FS.syncfs(false, ...)` calls with
     completion/error acknowledgement rather than exit-only sync. Deterministic Replay receives an
     explicit initial `PlayerProfileState` snapshot and an isolated in-memory write sink so
     replaying recorded inputs never double-increments counters or alters branches against an
     already-mutated live profile. Seen entries and unlocks grow **monotonically** (append-only);
     Profile Properties are **non-rewinding** (`set`/`clear` persist across Rollback, and
     re-executing a branch after Rollback reads the live profile).

2. **In-Memory Structured `Rollback` / `Rollforward` Ring Buffer Over Canonical Hydration:**
   - Promote `RuntimeCheckpointService`'s single retained checkpoint into a bounded, in-memory
     **Rollback** deque + **Rollforward** stack of structured Save File Format V1 payloads captured
     strictly at **player-facing wait boundaries** (Dialogue line wait, Choice prompt, Scene text
     wait, settled Room Exploration idle) **plus** the explicit settled
     `SceneActivityPreEntryPosition` boundary right before entering a modal `Stage Activity`—never
     on 1-second time-only ticks, mid-transition, or inside an active `CausalBarrier`, and
     de-duplicated at unchanged settled boundaries.
   - Bound history by **both** Project `rollback.maxSteps` (default `100`, engine-capped) and a
     combined Rollback + Rollforward memory byte budget (default `32 MiB`, oldest-first eviction;
     a single checkpoint exceeding the budget is skipped with a structured diagnostic rather than
     evicting active state). Keep history strictly in memory (never serialized into `.ntsav` bytes),
     and disable Rollback ring-buffer capture automatically during headless `noveltea test run`
     unless a test uses rollback/rollforward steps or rollback expectations.
   - Govern crossing behavior through Project-level `rollback` settings (`enabled` default `true`,
     `maxSteps`, `allowAcrossChoices`, `allowAcrossRoomTransitions`, `allowAcrossStageActivities`),
     plus explicit `blockRollback` barriers on Dialogue lines / Scene steps and
     `noveltea.rollback.block()`. Rewinding past a completed modal `Stage Activity` lands on
     `SceneActivityPreEntryPosition` and holds there awaiting explicit player continuation rather
     than auto-re-entering on the next tick; rewinding into an active `StageActivityFlowBlocker` is
     never permitted.
   - Assign each `TextLogEntry` a monotonic session `occurrenceId` mapped to its Rollback
     checkpoint so looped Dialogue lines jump to the exact visit (with evicted or blocked rows
     marked non-jumpable). Restore through a shared graphics-free structured candidate restore seam
     (`FlowExecutor::restore_session` + fresh Project VM `On Game Ready` Hydration) reused by both
     host and headless CLI: failed restore leaves the timeline intact; normal Load / Quick Load
     clears prior history and seeds the loaded state as step 0; diverging gameplay input (including
     an accepted `ContinueInput` emitted by Auto-Advance or Skip) truncates Rollforward (while
     opening Shell screens, Hide UI, or merely toggling Auto/Skip on or off does not); rapid
     multi-step host requests coalesce before Hydration.
     During headless `noveltea test run`, scanning for rollback steps or expectations grants
     *permission* to capture Rollback history only when Project `rollback.enabled` also allows it.

3. **Standard VN Playback Loop (`Hide UI`, `Auto-Advance`, `Skip`, `Quicksave`) & Purpose-Aware `voiceLocale`:**
   - Extend `TypedSaveSlotId::Kind` with `Quicksave` alongside `Manual` and `Autosave` so quick
     saves write and load the retained checkpoint directly without opening `SaveMenu`—remaining
     available even when `rollback.enabled` is `false`.
   - **Seen-credit boundary:** A Dialogue line or Scene text step earns seen credit in
     `PlayerProfileState` only when the player completes and advances past its **final page** via
     Continue, Auto-Advance, or Skip (never on initial display or an early page, protecting
     `[pause lock]` on later pages; canceled/aborted flows earn no credit); Dialogue and Scene
     choices earn credit upon selection. `seenKey` keys under `<recordKind>:<recordId>:<seenKey>`
     with precedence `seenTracking: never` > explicit `seenKey` > stable authored ID.
   - **Playback timing & stale-event rejection:** `textRevealSpeed` uses a bounded multiplier
     (`0.25–4.0`, default `1.0`, plus `instant`); `autoAdvanceDelayMs` is bounded `0–10000` ms
     (default `1500` ms) counted from the later of text reveal completion (`can_continue`) and
     active line `AudioPurpose::Voice` finish (when `autoWaitForVoice` is `true`). Tag pending
     auto-advance timers and voice completions with `(sessionRevision, lineOccurrenceId)` so stale
     completions after line/wait-replacing transitions (Rollback, Load, Profile switch, or
     `textLocale` publication replacing a wait or cue) are dropped, while an unchanged active Voice
     cue across a `voiceLocale` change retains its tag so its completion still satisfies
     `autoWaitForVoice` and triggers `autoAdvanceDelayMs`.
   - **Hide UI, Auto-Advance & Skip:** **Hide UI** is pure Host/RuntimeUI presentation state
     hiding gameplay HUD/Dialogue/SceneText/Choice layers while Stages stay live; any tap, click,
     key, or Android Back restores UI and consumes the event without advancing. **Hold Skip**
     fast-forwards while held (obeying `skipUnseen` identically to Toggle Skip) and stops
     immediately on release or focus loss; **Toggle Skip** stops on unread lines when `skipUnseen`
     is `false`, Choices (`skipAfterChoices` resumes Toggle Skip only *after* the player manually
     picks a choice—never auto-selecting), Room Exploration, and modal `Stage Activity` (ADR
     `0010`). `[pause lock]` is honored unconditionally on unseen lines (even if `skipUnseen` is
     `true`) and bypassed by active Skip once the line is `seen`.
   - **Purpose-aware `voiceLocale`:** Resolve `AudioPurpose::Voice` assets through
     `voiceLocale -> textLocale -> source` (with optional Project-declared voice-only
     `audioLocales`) using a helper that distinguishes an explicit `Source` realization from a
     missing locale realization so `voiceLocale` falls back to `textLocale` only when no variant is
     present. Key audio asset resolution by `{ AssetId, AudioPurpose }` across playback,
     `MandatoryAssetGate`, `StructuredPrefetch`, compiled validation, and locale-filtered export so
     one asset used as both Voice and SoundEffect resolves accurately per purpose; switching
     `voiceLocale` applies to subsequent Voice cues without interrupting or auto-advancing the
     current line or reloading fonts/text.

4. **Dedicated `SystemLayoutRole::Dialogue`, Per-Dialogue Layout Overrides & Retained `Dialogue Window`:**
   - Promote **`SystemLayoutRole::Dialogue`** (14th system role, fallback `system:/ui/runtime/dialogue.rml`
     supporting ADV — single-box visual-novel mode — and NVL — full-screen cumulative text mode —
     plus the compact tappable VN control strip `Back`, `Fwd`, `Log`, `Auto`, `Skip`, `Hide`,
     `Q.Save`, `Q.Load`), leaving `GameHud` focused on Exploration HUD chrome alongside `SceneText`
     and `SceneChoice` and unifying `<nt-active-text>` hosting and Continue handling behind one
     active Dialogue document selector. Migrate `tests/projects/feature-lab` atomically under
     `SCHEMA_VERSION_POLICY.md`.
   - Resolve Dialogue UI precedence as `Dialogue.layout` (optional per-Dialogue `LayoutId` mounted
     under `DialoguePresentationOwner`) → `SystemLayoutRole::Dialogue` (Project override or engine
     fallback). During `DialogueCallSceneSegment`, `conceal` hides the Dialogue Layout and
     suppresses Dialogue Continue, while `preserve` keeps the Dialogue Layout visible while the
     child Scene owns foreground Continue.
   - Add engine-owned **`Dialogue Window`** retention: Dialogue → Block → Line inheritance for
     `presentationMode` (open string, default `"adv"`), `windowPolicy: replace | append` (default
     `replace`), and static `PersistableValue` `meta` (shallow key-level merge from Dialogue →
     Block → Line, validated against optional Project `dialogueLineMetaShape`); Dialogue-level
     `includeChoicesInWindow` (default `false`) and bounded `maxWindowEntries` (default `100`); and
     per-line `clearWindow` / clear-window segment executing clear-before-append without erasing
     `TextLog`. Persist retained entries in Save File Format V1 with exact entry identity
     (`sequence`, `kind`, authored origin `{ recordId, itemId }` + `seenIdentity`, `speaker`,
     `markup`, frozen `rawText`, optional `CapturedMessageOccurrence` + arguments, `presentationMode`,
     `meta`): localized `CapturedMessageOccurrence` entries re-realize on locale switch while
     arbitrary `LuaTextExpression` results remain frozen as resolved on arrival.
   - Project `gameplay.dialogue.presentation_mode`, `gameplay.dialogue.window_entries[]` (with
     `is_current`, `age`, live `seen` resolved from the active profile, `meta`, and sanitized
     non-kinetic `body_rml` for prior entries matching `TextLog`), and transient
     `gameplay.dialogue.previous_line` for `replace`-mode crossfades; keep `<nt-active-text>`
     strictly on the single current revealing entry.

5. **Single Input Arbitration Order, Remappable `Input Action`s & Non-Colliding Android/Mobile Gestures:**
   - Establish one host input arbitration order:
     `Devtools (F10 / existing Android 2-finger hold) → Hide UI unhide → Shell → Modal Stage Activity → Scrolling RmlUi → VN Input Actions & Dialogue/Scene Touch Gestures → Stage Controller / Exploration`.
     Context changes (modal entry, Shell open, focus loss, Hide UI) cleanly release or cancel held
     actions.
   - Define two-tier **`Input Action`** bindings over `StageControllerKey`: built-in VN/Shell
     actions plus optional Project-declared custom actions (readable in `Stage Controller` Lua via
     `ctx.input:is_action_down(action)` and `on_action(ctx, action, pressed)`, with static compile-time
     validation of literal action names and fail-closed runtime validation for dynamically computed
     names). Store only player overrides in per-profile `RuntimeUserSettings` across keyboard and
     gamepad slots (plus mouse-wheel up/down for Rollback/Rollforward), protecting `F10` DevTools,
     preventing soft-lock unbindings on essential cancel/pause/confirm actions, and resolving
     same-context binding conflicts deterministically by unbinding/clearing the conflicting slot on
     the other action (rejecting the rebind cleanly if clearing the other action would violate a
     soft-lock guard).
   - **Android/mobile touch policy (preserving existing 2-finger DevTools hold):** Keep Android
     DevTools' existing two-finger hold (`1 s` toggle / `3 s` reset in `DEVELOPER_DEBUGGING.md`)
     completely untouched. Provide Dialogue/Scene-scoped touch gestures gated by
     `touchGesturesEnabled` (strictly inactive during Room Exploration, modal `Stage Activity`,
     scrollable RmlUi containers, and DevTools holds): single tap → `continue` / unhide, swipe
     left/right → `rollback` / `rollforward`, swipe down → `text_log`, and **swipe up → `hide_ui`**.
     Map Android system Back deterministically per context (`Hide UI → unhide`,
     `Shell screen → close/back`, `Modal Stage Activity → escapeBehavior`,
     `Dialogue/Gameplay → PauseMenu`). Keep VN touch controls reachable both on the Dialogue
     fallback strip (including `Back` and `Fwd`) and via a compact Scene Text / fallback touch
     action bar when `SceneText` is active or a custom layout omits controls.

## Considered Options

- **Split `RuntimeUserSettings` V1 cutover across two tickets (volumes/prefs first, keybinds second) or tolerate obsolete 2-field files:** Rejected because `SCHEMA_VERSION_POLICY.md` requires atomic single-shape V1 cutovers with fail-closed rejection of retired shapes; putting the complete typed representation (including empty `inputBindings`) into one codec cutover keeps store initialization and copy-settings unambiguous.
- **Commit `PlayerProfileState` writes synchronously mid-command instead of buffering on accepted runtime transactions:** Rejected because synchronous writes leak durable profile mutations from rejected candidates, failed Hydration, or Replay re-execution.
- **Persist the Rollback ring buffer inside Save File Format V1 or omit a byte budget:** Rejected because persisting 100 checkpoints bloats `.ntsav` files and couples `Save Contract` to undo history, while step-count caps alone fail to bound memory under large `append`-mode Dialogue Windows and TextLog histories.
- **Assign two-finger tap to `Hide UI` on Android:** Rejected because Android DevTools already captures the second finger immediately for its documented two-finger hold (`1 s` / `3 s`); using **swipe up** for `Hide UI` avoids gesture collision and preserves existing DevTools documentation and tests.
- **Hardcode comic speech-bubble coordinates in C++ or instantiate multiple simultaneous live `<nt-active-text>` presenters:** Rejected because RmlUi CSS/data-binding already owns arbitrary visual layouts; engine-owned `Dialogue Window` + `PersistableValue` `meta` + sanitized `body_rml` for prior entries unlocks ADV, NVL, speech bubbles, and phone-chat threads cleanly.

## Consequences

- `PlayerProfileState`, `profiles.json`, and `RuntimeUserSettings` are independently inventoried V1 persistence boundaries cleanly isolated per profile and outside `sc2:` Save Contracts, while Save File Format V1 extends atomically under `SCHEMA_VERSION_POLICY.md` for `Dialogue Window` retention and `Quicksave` slot kind.
- Phase 5B (Audio DSP, intro/loop markers, seek, Voice RMS) plugs directly into Phase 5A's five per-profile audio bus volumes (layering voice ducking cleanly over `AudioSystem::set_bus_volume`). Joint certification of Phase 5B audio DSP reconstruction across Phase 5A Rollback is owned explicitly by Phase 5B's convergence gate and Phase 5C's combined Reference Fixture G (not blocking Phase 5A certification `#767`).
- Phase 5C (Canonical Sparse Dialogue/Scene YAML shorthands & inline `[icon]`) will grill over the finalized Phase 5A + 5B Dialogue/Scene schemas in one clean migration pass across `tests/projects/feature-lab`.
