---
title: Rooms, objects, containment, and maps
description: How Rooms, Interactables, Features, Inventories, Locations, and Maps compose into the explorable world.
---

The explorable world is built from authoritative **Rooms** and exact semantic subjects. Presentation
geometry and navigation affordances point at that model; they do not create a parallel world graph.

## Rooms and Stage mounts

A **Room** is a semantic location owning Exits, Features, lifecycle, Reachability and an ordered
Stage stack. Exits are the authoritative navigation edges. Spatial geometry belongs to Stages;
see **Stages and spatial presentation**.

A **Feature** is a stable semantic sub-part of a Room or Interactable that can own Traits/Properties
and participate in Interactions. Room region bindings connect Stage Input Regions to semantic
subjects or Exits without giving the Stage ownership of gameplay behavior.

Room lifecycle Conditions and programs govern ordinary exploration entry/exit and rejection.
A directed story/scripted Room change remains a distinct operation.

## Interactable Definitions and exact Instances

An **Interactable Definition** describes a reusable object kind. An **Interactable Instance** is one
exact live object identity created from that Definition. The Instance owns Location, quantity,
enabled/visible state, Trait changes, local Properties, and Feature overrides.

Unique and fungible objects use the same model. A non-stackable Definition admits quantity one. A
stackable Definition permits positive quantity-bearing Instances subject to its stack limit. Two
Instances of the same Definition remain different semantic subjects until an explicit operation such
as Merge ends one identity. Quantity is part of the Interactable model; do not duplicate it with an
unrelated count Property.

A Room mount claims a Stage Node as a placement slot and declares exact Instance occupants.
Location controls semantic presence; the claim supplies geometry, not another copy of live state.
A Drop Surface claim allows the Room to commit a dynamic Stage-root placement when an Instance is
dropped. A shared continuous Stage can show occupants of several Rooms without merging Locations.

## Inventories and containment

An **Inventory** is a named container owned by another semantic identity, not a standalone global
record. Inventory references therefore identify both the owner and the Inventory ID. Membership is
derived from an exact Interactable Instance's **Location**.

An Instance can be unplaced, directly in a Room, or inside an admitted owner-qualified Inventory.
Moving an Instance changes that one authoritative Location. Inventory UI may group or sort members,
but those rows do not become new gameplay identities and do not change membership semantics.

Stack operations preserve exact identity rules: creating quantity does not imply automatic merging;
splitting creates another identity; merging explicitly chooses which identity survives; partial
transfer can split while whole transfer can preserve identity.

## Maps project Room topology

A **Map** is authored presentation and navigation affordance over Rooms and their Exits. Map Locations
reference Rooms. Map Connections reference authoritative Room Exits, and their endpoints are derived
from those Exits rather than authored as a second graph.

Map visibility, geometry, labels, and interaction affordances can differ from raw Room topology, but
activating a Map route still uses normal Room navigation. A Map therefore cannot create fast travel or
a connection that the Room model does not support merely by drawing a line between locations.

For exact Room composition, Interactable Instance forms, Inventory owners, Location variants, Map
geometry, quantity limits, and lifecycle program fields, use the generated Project schema reference.
