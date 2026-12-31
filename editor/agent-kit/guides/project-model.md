# Project Model, Identity, and State Boundaries

Read this guide for ownership, stable identity, reuse mechanisms, and which state survives Save,
Rollback, Profile switch, or presentation teardown. Exact record shapes live under
[`../reference/project.md`](../reference/project.md), [`../reference/common.md`](../reference/common.md),
and [`../reference/traits.md`](../reference/traits.md).

## Ownership and identity

- A **Project** (`project.yaml`) owns game-wide settings, startup entrypoint (`room`, `scene`, or
  `dialogue`), localization policy, distribution notices, Player Profile declarations (Unlocks and
  Profile Properties), Input Action definitions, Rollback policy, and the initial Interactable
  Instance registry. It is not a generic gameplay subject or Property owner.
- Top-level records have stable IDs scoped to their collection (`records/<collection>/<id>.yaml`,
  except Layouts at `records/layouts/<id>/layout.yaml`). A Room and a Character may share the same
  ID string without colliding.
- Nested identities (Room Exits, Features, Dialogue blocks, Scene events, Character presentation
  parts) are scoped to their owner. Labels and visual order are presentation only; never treat them
  as identity.
- Tracked YAML uses bare IDs for statically typed collection/registry references and qualified
  references only where polymorphic (such as Composition resource values or `Condition` targets).
  Source defaults expand on read; `noveltea entity inspect <collection> <id> --provenance` shows
  explicit vs. defaulted fields.
- `speech/<audio-asset-id>.json` holds Voice timing for one Audio Asset. It is strict JSON owned by that Asset, not a
  record. See [`audio-and-video.md`](audio-and-video.md#voice-timed-text).
- **Script Modules are file-backed only** (`kind: project-file` under `scripts/`). Persisted
  `records/scripts/*.yaml` records never embed inline Lua; inline Lua snippets exist only on
  expression, condition, and command records. See [`../reference/records/scripts.md`](../reference/records/scripts.md).

## Definitions, Instances, and occurrences

- **Definition:** reusable configuration (for example an Interactable Definition with presentation,
  stackability, Features, Inventories, Traits, and Property defaults). Never a live subject.
- **Instance:** exact live gameplay identity (an Interactable Instance owning Location, quantity,
  enabled/visible state, Trait deltas, local Properties, and Feature overrides).
- **Occurrence:** presentation of an existing semantic identity in a Stage, Room slot claim, Scene
  actor slot, or Dialogue Stage Slot. Occurrences never create or move gameplay identities.

## Reuse: Archetypes, Traits, and Properties

- **Archetype:** same-kind structural inheritance (`room`, `character`, `interactable`) via JSON
  Pointer overrides. Not a runtime identity or Interaction subject.
- **Trait:** named Property-backed capability contract attachable to compatible owners and
  matchable by Interaction subject selectors. When multiple Traits supply a Default for the same
  Property ID, those Defaults must agree exactly.
- **Property:** typed owner-local value (`localProperties` on concrete owners/Room Features;
  `defaultProperties` on reusable Definitions/Interactable Features). Use **Variables** only for
  truly global state. Behavior belongs in Interactions, Scenes, Dialogues, or Lua.

## Four-way state separation

Keep these lifetimes strictly separate—do not store one tier's data in another:

| State tier                                           | Stored in                          | Survives Save/Load?                 | Rewinds on Rollback?                                              | Shared across Save slots?                               |
| ---------------------------------------------------- | ---------------------------------- | ----------------------------------- | ----------------------------------------------------------------- | ------------------------------------------------------- |
| **Player Profile** (`profile.json`, `settings.json`) | Per-profile dir (`profiles/<id>/`) | Outside saves (live profile)        | **No** (seen/unlocks monotonic; Profile Properties non-rewinding) | **Yes** (within same Profile; isolated across Profiles) |
| **Authoritative Save** (`SessionState`)              | `.ntsav` save file                 | **Yes**                             | **Yes** (restored via Hydration)                                  | No (per save slot)                                      |
| **Rollback History**                                 | In-memory ring buffer              | **No** (cleared on Load)            | N/A (provides rewind/rollforward)                                 | No                                                      |
| **Disposable Presentation**                          | Live host/VM/GPU                   | **No** (rebuilt from desired state) | **No** (retired/reset on restore)                                 | No                                                      |

- **Player Profile** holds seen-content ledger, Project-declared **Unlocks**, **Profile
  Properties**, and `RuntimeUserSettings` (scales, 5 bus volumes, playback prefs, `textLocale`,
  `voiceLocale`, subtitle prefs, `inputBindings`). Profile writes flush durably **only after** the
  enclosing runtime transaction succeeds.
- **Authoritative Save** holds gameplay Properties, Variables, Locations, quantities, Room/Flow
  position, retained **Dialogue Window** entries, desired Stage/Light/Model/Material/Audio/Audio
  Filter state, and authoritative gaze/IK targets.
- **Rollback** snapshots player-facing wait boundaries (plus pre-entry before modal Stage
  Activities) in memory, bounded by `rollback.maxSteps` and a byte budget.
- **Disposable** covers Stage Controller Lua closures/handles, transient spawned nodes, SFX voices,
  DSP delay lines, `audio.seek` cursors, crossfade `fadeMs` ramps, automatic blink/speech envelopes,
  and SpringBone velocities.

## Distribution notices

- `project.yaml` `distributionNotices` packages plain-text `.txt`/`.md` files unconditionally under
  `licenses/`. Asset `attachments` with `purpose: distribution-notice` ship only when that physical
  Asset is packaged.
- Engine/library licenses come from the target's certified player template under `system:/licenses/`
  and are shown separately in the `licenses` System Layout. See
  [`../workflows/AUTHORING.md`](../workflows/AUTHORING.md).
