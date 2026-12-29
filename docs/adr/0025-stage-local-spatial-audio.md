# Resolve spatial audio once per mounted Stage

Status: accepted design for [3D Positional Audio](../rendering/plans/PRESENTATION_ROADMAP.md#5-3d-positional-audio-audiosource--audio-spatial-binding) ([#988](https://github.com/Cruel/nt/issues/988), implemented by #991–#1001, #1003 and certified on #1002).

Stacked Stages have independent coordinate spaces. A Camera looking down a street
cannot locate a sound in a separately mounted shop interior. At the same time,
showing the street through a second Camera must never double the sound of its
fountain. Give each mounted Stage one logical Audio Listener and mix each source
occurrence once. Default to the first visible viewport Camera in authored order.
An explicit listener must be a permanent, addressable Node owned by this
Stage. Reaching into a mounted Composition would make a Stage depend on its
private structure. A Render Surface never elects a listener by itself.

A feed on a monitor can opt into sound by declaring a listener. Without a
visible viewport or an explicit listener, the mount contributes zero gain.
A missing explicit listener also silences the mount. Falling back to a
different Camera could suddenly move the entire mix. Keep playback advancing
on its own clock while muted so revealing a viewport neither restarts the
ambience nor releases a backlog of sounds. Individual Node visibility,
opacity and culling have no acoustic meaning.

## One evaluator for playback and inspection

The pinned miniaudio engine defaults to a limit of four listeners. Assigning
one index per mount would make capacity depend on the Stage stack and the
number of overlapping transition endpoints. Its stereo spatializer also
halves both channels straight ahead, yet leaves both at unity at coincidence.
Compensating by doubling every voice would boost the near channel at the side.

Keep the whole acoustic calculation in a pure C++ evaluator in
`noveltea_domain`. Resolve the pose in the Stage listener's frame and compute
one target pair of left and right gains, including distance, cone, cutoff,
Stage audibility, transition envelope and balance. The Editor can show the
same targets and domain tests can exercise the complete model without a
device. The audible signal also reflects smoothing, filters and volume.
Keep `MA_SOUND_FLAG_NO_SPATIALIZATION` on the backend sound. There is no
backend listener assignment, second attenuation pass or Doppler pitch shift.

Apply the pair once, after pitch resampling and before instance and bus DSP.
Initialize it before the first sample, including ordinary numeric pan.
Ramp changed targets linearly from the current gains over 5 ms of mixer
frames. Changing pitch must never change that duration. The stock pan setter
steps immediately, which can click even with frequent frame updates. Use
the same allocation-free audio-side stage for ordinary pan and full spatial
playback. Adding or clearing an instance filter must preserve that stage.

## What follows the picture

Live sound follows the evaluated Node and listener, including parent motion,
Stage Controller samples and Reactive Drivers. This extends the visual use of
drivers in [ADR 0005](0005-declarative-motion-and-composition-contracts.md).
Consume their existing sample once. A second evaluation could advance a spring
twice or give the listener a different pose from the picture. The resulting mix
has no authority over picking, Flow, Replay or checkpoints.

A snapshot captures the source pose when the cue is admitted. The listener
remains live, so a Camera turn still moves the sound. Tracking follows the
same live occurrence until it disappears, then holds its last valid pose.
If the whole mount disappears, hold the last listener-relative mix for the
rest of the transient. Reusing its address must never move a ringing sound
to a replacement actor.

A bound Voice can follow its speaker in stereo without losing intelligibility
at a distance. Full World spatialization treats the sound as a point. Fold
stereo to mono in a bounded, allocation-free data source wrapper on that voice
so ordinary stereo playback and point playback can share the same prepared
Asset and streaming path. Meter the original Voice before folding and spatial
gain so channel cancellation or distance cannot suppress the Speech Signal.
Keep the ducking and filter rules in
[ADR 0012](0012-audio-dsp-looping-and-speech-reactivity.md).

## What survives restoration

The Stage Node's durable key identifies its sparse playback overrides. Saving
a second desired audio instance for the same attachment would give two owners
authority to restart or stop it. Reconstruct loops from the declaration and
its overrides. Passive Save leaves the live mix alone. Playback position,
one-shots, pitch jitter and evaluated spatial gains remain disposable.

An independently owned desired audio loop can also track a durable target.
It saves the binding with the loop. Snapshot playback would require saving a
past pose that the current Stage may no longer contain, so desired loops
support tracking only. A valid target can belong to an unmounted Room. The
loop can be created or restored dormant and needs no voice or lease until
the target mounts. This also applies to a Room Anchor identified by Room
and anchor ID.

Room navigation commits the new visit before playing its transition. Retain
outgoing audio and leases only for the transition mix after commit. Sharing
this lifetime with candidate session replacement would risk fading or
destroying live voices before a new session is accepted. A continuous source
present on both sides keeps one cursor and contributes once. Summing two
equal-power weights would boost that correlated signal at the midpoint.
Keep its transition gain at unity for Dissolve and Material. Fade through
color takes the single source through silence. Evaluate outgoing sound
from retained poses without running outgoing Controllers again.
