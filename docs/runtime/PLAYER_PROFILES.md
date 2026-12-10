# Player Profile Persistence

The player profile persistence foundation (#759) separates cross-playthrough
progression and user settings from session checkpoints and Save Contracts.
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

## Integration status

This is the persistence boundary, not the completed player profile feature.
Project compilation and declaration validation, runtime candidate and replay
integration, exact seen-credit emission, Lua and shell commands, RmlUi
projection, host session lifecycle, and Web IDBFS synchronization still need
to be connected under #759. No change to the Save Contract hash is required
by the repository.
