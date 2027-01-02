# Keep input authority with the owner of the displayed content

Status: accepted for [#1116](https://github.com/Cruel/nt/issues/1116). Implementation is pending.

A clue can appear in a Character's hand, in an Inventory and in a live view inside a modal
Layout. Each view can help the player select the clue. The view alone cannot decide whether
the player may inspect, give away or move the underlying Interactable Instance.

Keep display, hit testing and command authority separate. Share the picture, map each input
to one eligible owner and let that owner validate the operation. This extends
[Room and Stage ownership](0008-room-stage-ownership-continuity-and-spatial-interaction.md),
[Stage Activities](0010-stage-controllers-and-activities.md) and
[spatial queries and HUD Channels](0031-stage-controller-spatial-queries-and-hud-channels.md).

## A camera feed has one producer and may have many displays

A screen Layout declares a named port. Its Mount connects the port to a public Stage
occurrence and a named camera output. This lets two copies of the same Layout show
different clues and prevents a late event from reaching a replacement after a remount.
Persist declarative connections where the Mount persists. Resolve live identities again
after restoration.

The renderer retains the completed output through submission. Each display samples it with
its own fit, crop and flips. An element must participate in normal RmlUi clipping, ordering
and opacity. A separate viewport behind a transparent hole cannot honor those rules.
Reading pixels back or copying a texture per display would also defeat sharing.

An in-world LayoutSurface is a producer early in the frame. Its Layout must finish before
a Stage camera can draw the panel. A screen Layout samples the completed Stage picture
later in the frame. Forbid camera embeds in LayoutSurface documents, even when the current
camera appears unrelated. Otherwise a change in mounts or visibility could require a
different pass order or introduce feedback.

The panel's author chooses its logical dimensions. Use that same extent for the document,
the render target, any Material pass and the conversion from the hit region into document
pixels. A window resize should neither change how a keypad wraps nor allocate a full
window of pixels for each keypad. Keep the Layout's text scale choice for accessibility.

## The player interacts through one visible display

Both producer and consumer must opt into forwarding. Follow one hop to the producing
Stage's Controllers. Preserve modal, Shell, pause and focus rules at both ends. A
monitor cannot navigate an Exit, invoke a remote Hotspot or receive a drag on behalf of
something in its image.

Use the same mapping in both directions. A pointer maps from the visible display into
producer pixels. A gamepad reticle starts with a point in producer pixels and must find
an admitted display showing that point. Restricting queries to pointer callbacks would
break gamepad inspection. Checking only that the feed is connected would let the reticle
reach behind an overlay or into a cropped-out area.

Capture pins the display and the inner target. A player rotating evidence often moves
past the edge of a small screen element. Its affine transform still gives a meaningful
position, so continue the captured gesture and omit fresh hit details outside the image.
A ray leaving a physical panel has lost its target. Cancel there and consume the pending
release. In both cases hover alone never takes keyboard focus.

A surface-only Activity needs its own connected overlay and a non-pointer way out. A
mixed Activity can show its own feed on its own monitor. Borrowing a Room mesh as a
modal input owner would couple the suspended Room to the Activity's lifetime. Keep
the existing pre-entry checkpoint, read-only subtree and single primary outcome.

## A held prop has one pose for its intended use

A Model Socket changes the frame in which a child Stage Node's local transform is
evaluated. Keeping it on the child preserves ordinary hierarchy, identity and attachment
rules. Select the immediate parent's Model or a specific cast entry at that parent.
Several Characters can share an anchor. Bind to a stable Model Binding or canonical
Humanoid Rig bone so import order cannot silently move the prop to another hand.

Use the evaluated Model Node frame, including the realized Character profile offset.
An inverse bind matrix describes how to deform a mesh and would cancel the rest offset
the prop needs. Solve ordinary targets before Models and socket chains from parent to
child. A gaze or IK target that needs the result of that solve would make the answer
depend on evaluation order.

Draw and pick an interactive prop from the same reconstructible pose. Extend the
[Model picking rules](../rendering/MODELS.md#picking) through the tracked ancestry.
For a purely cosmetic accessory the author can select the final visual pose, including
springs. This restriction extends through the entire subtree and indirect spatial reads.
A decorative child driving a gameplay Camera or aim target would still let disposable
motion affect the next action. A hidden, absent or 2D cast occurrence suppresses its
socket subtree until there is a usable Model again.

## A drag chooses a destination once

Keep the gesture in the Host. Dragging and accessible selection converge on the same
source identity, receiver checks and commit. An Inventory row represents an exact
Instance in an owner-qualified Inventory. Other screen Layouts can supply declared
scalar data. A string matching an Instance ID grants no Inventory rights.

The destination determines what the player is asking to do.

- A Room claim can admit explicit placement. Commit the selected UV or slot through
  the existing Drop operation. Its stage-root result survives independently of the
  surface. The accessible path uses labeled points or slots so it never needs a
  random sample.
- A semantic subject can complete an explicitly mapped two-slot Verb. Hotspots that
  resolve to the same subject must agree. A Verb Offer describes only the starting
  slot, and evaluating an Interaction Guard on hover could disclose a puzzle answer.
  For Show and Give, order alone must never give the clue away. A unique primary can
  resolve ambiguity. Otherwise let the player choose.
- A designated Input Region delivers one typed drop to its owning Controller. Ambient
  effects use existing command batches. Activity effects remain confined to its
  declared outcome.
- A connected screen Layout zone sends one Layout Signal or HUD event. An in-world
  panel document lacks that semantic connection. Giving it an implicit owner would
  bypass the Mount's connection and occurrence checks.

An examine-only region on a desk can coexist with placement on the tabletop. An
unavailable Give action must still block a drop onto the floor behind a witness.
Distinguish an unrelated region from a matched but unavailable action. On release,
recheck the intended recipient and reject a stale selection. Never retry on another
recipient. The Command Builder retains exclusive subject capture while open.

## Replay starts at the accepted operation

Keep drag state, hover, focus, capture, image leases and visual pose history disposable.
Passive Save leaves them alone. Successful restoration reconstructs the committed state
and discards old input. Scrub and Skip cannot manufacture an activation. Preserve clock
ownership during pause.

Record the accepted named command, signal, explicit placement, ambient command batch
or Activity outcome. Replaying a pointer path would depend on the display size, current
crop and frame cadence. Replaying both a drop callback and its command batch could apply
the same effect twice. The existing semantic boundaries avoid both failures.
