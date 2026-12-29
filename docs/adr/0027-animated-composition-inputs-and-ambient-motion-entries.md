# Animate Composition Inputs as values, and give Nodes named ambient motion entries

Status: accepted design for [Parameter Coordination](../rendering/plans/PRESENTATION_ROADMAP.md#4-parameter-coordination-unified-binding--integrated-reference-witness) ([#1021](https://github.com/Cruel/nt/issues/1021)). Several ambient tracks per Node ([#1022](https://github.com/Cruel/nt/issues/1022)), named entries ([#1023](https://github.com/Cruel/nt/issues/1023)), Motion Tracks on inputs ([#1025](https://github.com/Cruel/nt/issues/1025)) eased Scene changes ([#1026](https://github.com/Cruel/nt/issues/1026)), Lua changes ([#1027](https://github.com/Cruel/nt/issues/1027)) and Global Property sources ([#1028](https://github.com/Cruel/nt/issues/1028)) are implemented; the rest is not yet.

This amends [ADR 0005](0005-declarative-motion-and-composition-contracts.md), which let a Node bind one ambient Motion Track and applied Composition Inputs only when a Stage was composed. Its evaluation order and its split between saved, finite and disposable state still hold.

## An animated input is one value

A Motion Track or an eased change moves the Composition Input itself. Every binding that reads the input is then evaluated again, and the bound Node's own tracks and operations apply on top.

The input has its own small stack, in the order ADR 0005 uses for Node channels:

1. default
2. mount value or Global Property
3. Stage or Room resolve hook
4. saved override
5. Motion Track, replace
6. eased change (a finite operation)
7. Motion Track, additive

The result feeds the bound parameter at its authored or desired layer.

We rejected expanding an input track into one channel per bound parameter. Those channels would compete with the Nodes' own tracks, would need new conflict rules, and would have to be expanded again through every nested Composition. With one value, `Wind` means the same thing everywhere it is read.

The cost is a per-frame path beside composition-time binding. It recalculates only the bindings that depend on an animated input, never recomposes the Stage, and does nothing in a Project that animates no input.

**Stage Controllers and Reactive Drivers cannot write inputs.** Their output is disposable and applied after gameplay picking. An input can drive a transform, so a disposable write there could move a click target that Load and Replay cannot reproduce.

**No track may target an input that reaches a playback rate.** The phase of a track would then depend on the history of another, and scrubbing would no longer be a pure function of time. Instant changes stay legal, and an eased change switches such an input at its start.

## An eased change saves its result first

An eased change commits its final value when it starts, like a `commit` motion operation, and only the picture moves. Skip, Load, Rollback and replacement therefore all agree on the same state. Replacement is per input, because two cues often change different inputs of the same mount.

An eased clear follows the live value underneath it, so a Global Property that changes meanwhile does not cause a jump at the end.

## Nodes hold named ambient entries

A Node holds up to 8 ambient entries. Each has an ID, a reference to an inline or catalog track, and its own enabled state and rate.

One track per Node forced unrelated loops to share one length. Adding a second animation would silently change the timing of the first. Inline tracks also could not be bound by the Node that they animate, so a one-off flicker needed a catalog record.

Bindings, Scene cues, saved overrides and saved Model phases address an entry by its ID. The track reference cannot serve as the identity, because a Composition may bind the track itself to an input. A list index cannot either, because reordering would retarget saves.

With several tracks on one channel, all replace layers apply before all additive layers, for every property. Two authored, enabled replace tracks on the same channel are an error. If a binding or a cue creates that conflict at run time, the last one in Node order, then list order, wins with a warning.

## Consequences

- The authored motion shape, the Composition binding targets, the ambient `stage-motion` cue and the saved motion and Model phase shapes change together, with no reader for the old forms.
- Projects without ambient motion keep the same Save Contract hash.
- Capacity checks must assume the highest value a Response Mapping, track or eased change can reach.
