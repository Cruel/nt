# Player Profiles and Settings

Player profiles keep progress and preferences that outlive one playthrough, such as unlocks, seen text
and volume. They are separate from save slots and the Save Contract.
Its domain types live in `noveltea_domain`, text codecs in `noveltea_content`,
and storage and repository coordination in `noveltea_runtime`.

## Storage and compatibility

A filesystem profile store owns a project-specific root:

- `profiles.json`: V1 registry, with schema identity
  `noveltea.player-profile.registry`, active profile ID and profile labels.
- `profiles/<id>/profile.json`: V1 progression, with schema identity
  `noveltea.player-profile.state`, seen identities, unlocked IDs and property
  values.
- `profiles/<id>/settings.json`: existing Runtime User Settings V1 codec.
- `profiles/<id>/saves/`: existing typed save-slot format.

The registry and progression have independent version contracts. Profile
properties and unlocks are reconciled against current declarations when read:
new properties receive their declared defaults, retired properties and unlocks
are ignored, and invalid values for retained properties are rejected.
Seen identities retain their authored record and local identity, including
both the step and option of a Scene choice. An explicit seen key is scoped
to its record kind and record ID; a never-track policy takes precedence.

The in-memory store implements the same repository-facing interface for
isolated tests and nonpersistent consumers. Successful filesystem mutations
notify the supplied write observer; browser-specific synchronization is a
host responsibility.

## Repository publication

The single-owner repository creates a default profile if no recoverable
registry exists. Corrupt documents are backed up before replacement. Corrupt
registry recovery scans the profile directories for intact progression
documents and chooses the lexicographically first ID. Creation starts with
fresh progression and settings unless settings are copied explicitly through
the existing settings codec.

If the active profile's progression file is missing at startup, the repository
reports the loss and recreates default progression under the same ID. Its
settings and slots survive. Switching to a missing target still fails. If a
damaged progression file cannot be backed up at startup, play continues with
in-memory defaults. Every flush, including one triggered by automatic seen
credit, must preserve the original before replacing it. A failed backup leaves
the accepted state pending and prevents a profile switch until retry succeeds.

Switching first retries any pending progression write, prepares the target,
then persists the replacement registry before publishing the new active
profile and incrementing its generation. The caller is responsible for
confirmation and non-failing session teardown at this boundary. Active
deletion publishes a replacement registry before removing the old profile's
storage.

Progression snapshots are submitted only after successful session publication.
The repository rejects stale generations and nonmonotonic seen/unlock sets.
An accepted snapshot remains authoritative in memory even if its durable
write fails; the repository records a pending flush and reports diagnostics.
Retry and shutdown explicitly attempt to persist the accepted snapshot.

## Project declarations

The optional Project manifest fields `profiles`, `unlocks`, and
`profileProperties` compile to typed profile declarations independently of
the Save Contract. `profiles.allowMultiple` defaults to true. Unlocks are
keyed by ID and declare `kind` (`cg`, `music`, `ending`, `achievement`, or
`custom`), optional localized Message references `title` and `description`,
and an optional Asset reference `asset`. Profile Properties are keyed by ID
and use the existing State Shape syntax with a required `defaultValue`.
Compiled declarations validate Message and Asset references and property
defaults. Projects omitting these fields retain their existing wire and Save
Contract behavior.

Profile Conditions and Gameplay Commands use the declared IDs directly:

```json
{"kind":"profile-unlocked","unlockId":"ending","unlocked":true}
{"kind":"profile-property","propertyId":"count","operator":"greater","value":0}
{"id":"unlock","kind":"unlock-profile-entry","unlockId":"ending"}
{"id":"set","kind":"set-profile-property","propertyId":"count","value":1}
{"id":"clear","kind":"clear-profile-property","propertyId":"count"}
```

`unlocked` defaults to true. Equality and inequality support all compatible
State Shapes; ordered comparisons require non-null numbers or strings.
Unknown IDs and incompatible literal values are rejected by the compiled
project validator. Clearing restores the declared default rather than deleting
the property. Immediate command batches validate against their own staged
profile snapshot, including conditions that read earlier writes in that batch.
Flow prediction treats profile conditions as unknown and invalidates cached
condition facts at profile mutations rather than assuming a future value.

## Lua access

`Game.profile` and `noveltea.profile` expose the same typed API:

```lua
local unlocked, err = Game.profile.is_unlocked("ending")
local count, err = Game.profile.get("count")
local ok, err = Game.profile.unlock("ending")
local ok, err = Game.profile.set("count", count + 1)
local ok, err = Game.profile.clear("count")
```

Reads return a value and nil on success, or nil and an error message on
failure. Mutations return true and nil, or false and an error message.
Null values use `Data.null`; nested arrays and objects are returned as fresh
tables. Assignment interprets empty tables using the declared State Shape.
Unknown IDs, incompatible values, cyclic tables, sparse arrays, mixed table
keys, and non-finite numbers fail closed without changing the profile.

Gameplay Lua writes enter the same candidate-local draft as typed Gameplay
Commands. On Game Ready (including restored sessions), Pure Script Contexts,
Static Layout initialization, and Stage Controller callbacks have read-only
profile access. Retained Lua functions do not retain a capability after the
engine-selected invocation ends.

Gameplay Layout Lua callbacks receive a revocable profile write scope when
the runtime is running and no other runtime publication is pending. Reads
within that callback see its draft. The callback must complete without an
RmlUi error or rejected UI action; input consumption is not a success
signal. The host routes a one-shot, session-owned transaction containing
the profile mutations and captured gameplay actions. If routing drops it,
the profile changes before admission, an action fails, or publication is
rejected, the draft never reaches durable storage. Deferred commands are
held with that transaction rather than drained by an unrelated tick.
Session replacement, Playback-control and Shell commands must be requested
separately from profile mutations. Shell, static and preview Layout contexts
remain read-only; busy runtime callbacks cannot borrow profile write authority.

## Runtime user settings

`settings.json` holds the player's `RuntimeUserSettings`. They never enter a gameplay save. The strict
codec is `engine/src/core/runtime_user_settings_codec.cpp`: every field is required and unknown fields
are rejected. The fields cover UI and text scale, five volumes, speech blip volume (`speechBlipVolume`, finite
`[0, 1]`, default `1.0`, multiplied with Sound Effect volume; `0` mutes blips), text reveal,
synchronize text to voice (`syncTextToVoice`, boolean, default `true`), auto-advance and skip,
touch gestures, subtitles, text and voice language, and input bindings.

- **Loading:** invalid or unreadable settings are backed up, reported and replaced with defaults. If
  the backup fails, the original file is left alone until the player saves settings.
- **Scales** are limited by the Project's accessibility policy. A disabled scale is `1.0`.
- **Text language:** a new profile uses the Project default. A stored language is used if the Project
  still supports it and the host did not choose one.
- **Changes** are checked, saved, then applied. A failed save changes nothing.
- A rejected Project replacement restores the earlier settings with the earlier game.

### Add a setting

1. Add the field, its default and a `RuntimePlayerPreferenceChange` type to
   `engine/include/noveltea/core/runtime_user_settings.hpp`. Apply and check the change in
   `engine/src/core/runtime_user_settings.cpp`.
2. Read and write it in `engine/src/core/runtime_user_settings_codec.cpp` and
   `editor/src/shared/project-schema/runtime-user-settings.ts`.
3. Show it to Layouts: `engine/contracts/rmlui-data-model.json`,
   `engine/src/ui/rmlui/runtime_ui_data_model.cpp`, and the built-in menu
   `engine/assets/system/ui/menu/settings-menu.rml`. New menu labels go in
   `engine/src/core/message_realization.cpp` and
   `editor/src/shared/project-schema/system-messages.ts`.
4. Use the value where it takes effect. `engine/src/engine.cpp` saves and applies changes.
5. Test in `tests/core/runtime_user_settings_tests.cpp` (`noveltea_content_tests`) and
   `tests/ui/runtime_ui_data_model_tests.cpp` (`noveltea_ui_backend_tests`), and run
   `noveltea-schema-version-policy`.

### Input bindings

Engine and Project defaults come from the Input Action catalog in
`engine/include/noveltea/core/input_actions.hpp`. Settings store only the player's changes.

- A missing or null device uses the default. An empty list unbinds it. A list holds at most two keys.
- Assigning a key removes it from other actions whose input context overlaps. Controller actions may
  share keys with actions used only in visual-novel mode.
- Cancel, Pause Menu and UI Confirm must keep a keyboard key and a gamepad button. A change that would
  remove the last one is rejected.
- Wheel input cannot be used for those actions, held Skip or custom Controller actions. F10 is reserved
  for developer tools.
- Bindings for actions that no longer exist are dropped. Bindings that break the current rules are
  reset to defaults without losing other settings.

## Browser persistence

Successful player save-slot writes mark the IDBFS mount dirty. The bridge
coalesces writes into asynchronous outbound syncs, acknowledges the synced
generation, and schedules a follow-up when newer writes arrived during sync.
Failure retains dirty state, reports a structured diagnostic, and permits
retry on subsequent writes or an explicit flush. The profile and settings stores use the same bridge.

## Runtime transaction ownership

`RuntimeProfileProgression` holds the accepted profile snapshot and allocates
a transaction-local draft only on mutation. Candidate-local reads include
the draft. The Runtime Session retains uncommitted writes across pending
presentation admission and Room precommit, discarding them on failed
transactions and rollback. Hosted sessions additionally wait for accepted
host presentation and UI publication. A replacement session inherits the
active snapshot but defers repository writes until admission; a destroyed
candidate cannot publish. Hydration itself does not emit seen credits.

The optional `RuntimeProfileContext` connects a session to the repository
generation or supplies an isolated initial snapshot. Playback recording
captures the initial profile; replay reads that snapshot and keeps its
mutations isolated from live progression. Ending replay restores the
previous live profile. Accepted writes that fail durable persistence remain
authoritative and report a warning, leaving the repository pending retry.

Seen credit follows successful semantic Continue and Fast Forward
operations on blocked text and successful Choice selection, not initial
text publication or reveal-progress updates. Dialogue Continue additionally
checks the final authored page. Scene pagination remains a presentation
concern; Continue is the semantic advance emitted by the final-page UI.
Scene Fast Forward also credits reached input-waiting text instructions
that are advanced without installing a separate input blocker. Immediate
text is not credited merely because it was displayed.

Dialogue lines and choice edges, Scene `show-text` instructions, and
individual Scene choice options accept these optional authored fields:

```yaml
seenTracking: normal
seenKey: opening-introduction
```

The default is `normal` with no explicit key. A nonempty `seenKey`
shares one identity among items with the same key within the same record
kind and ID; it cannot collide with another Scene or Dialogue. Setting
`seenTracking: never` overrides even an explicit key. Without an override,
the runtime uses the immutable authored composite identity. Retained
Dialogue Window entries carry the same fields.

## Host integration

The packaged player binds a filesystem-backed repository beneath its
platform writable root (including the mounted Web IDBFS root).
`profiles.json` selects the active profile, whose save slots and settings
are installed with the loaded game. Editor/tooling hosts without explicit
profile storage keep their isolated injected save store. Candidate startup
cannot persist gameplay progression or write slots before admission;
stopped Title candidates discard their speculative progression and
autosaves. Settings changes prepare UI realization, persist the canonical
settings document, then commit the prepared UI environment.

On Web, the profile store and its per-profile slot stores share the
dirty-write observer. Browser acknowledgement remains asynchronous; a
successful virtual filesystem rename alone is not an IDBFS acknowledgement.
No migration from legacy global save directories is performed; those files
are left untouched.

## Shell profile management

When `profiles.allowMultiple` is true, the Shell exposes
`shell.profiles_allow_multiple` and `shell.profiles` (an array of
`{id, label, active}` entries). Authored Shell layouts can use these RmlUi
callbacks:

```text
shell_profile_create(id, label, optionalCopySettingsFromProfileId)
shell_profile_switch(id)
shell_profile_rename(id, label)
shell_profile_delete(id)
```

Layout Lua has the equivalent Shell methods `create_profile`,
`switch_profile`, `rename_profile`, and `delete_profile`. The Shell
requires confirmation for a switch during gameplay, and for deletion;
active-profile deletion is only admitted from Title. Cancellation does not
replace the session. A successful switch returns to Title without executing
the target profile's entrypoint.

The repository flushes accepted pending writes and loads target data before
the host loads the selected text catalog and prepares a new Project Lua VM
and stopped runtime in that language. A retired text locale falls back to
the Project default and a retired Voice locale follows text. The Layout
Realizer's existing atomic publication path stages the complete Title
document set. Its final admission callback prepares settings realization,
publishes the replacement registry, retires the old session and checkpoint
service, and swaps the profile and settings. Failed admission discards only
the candidate and restores the previous font fallbacks and asset locales.
Successful admission updates mounted translations, world resources, audio
resolution and prefetch for the new profile before Start. Active deletion
removes the old directory after publication.
Late thumbnail captures use process-unique capture tokens in addition to
the host generation guard.

## Read-only profile projection and source certification

The RmlUi `noveltea` data model exposes the accepted profile independently
of the gameplay publication revision:

- `profile.available`, `profile.seen_count`, and
  `profile.pending_durable_flush`.
- `profile.unlocked.<id>`: a boolean for every declared Unlock, including
  locked entries.
- `profile.unlocks`: Unlock metadata and localized Asset URLs for galleries.
  See the [RmlUi field contract](../ui/RMLUI_DATA_MODEL_CONTRACT.md).
- `profile.properties.<id>`: the current typed property value, including
  recursive objects and arrays.

These values are detached, read-only snapshots. They update after runtime
admission, locale commit, or profile replacement; a speculative draft
does not update the data model. Use the typed Lua APIs to request writes.
The native Project source validator recognizes direct literal calls to
`Game.profile` and `noveltea.profile` in admitted Lua and RML sources,
including inline sources and event attributes. It reports unknown IDs
and closed literal assignments that do not match the declared State Shape.
Computed values, aliases, and expressions outside its closed literal
grammar still receive strict runtime validation.

Unlock Asset references are global package-inclusion roots, even if the
ordinary gameplay reference inventory does not mention them. Native and
reference artifact preparation retain these roots before localized Asset
selection and unused-Asset pruning.

Adding profile declarations does not change the Save Contract hash.
