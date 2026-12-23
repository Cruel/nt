# Prepare models on the host and keep playback independent of the evaluator

Status: accepted (2026-12-13; #786 / #777, maintainer acceptance without a passing CI revision). See the [certification ledger](../architecture/certifications/model-foundation-certification.md) for exact tested revisions, results and the CI verification handoff.

An artist can re-export a glTF scene with duplicate names and a different node order. Its
animation can move an explicit Input Region, so changing the target or interpolation can
change a gameplay hit. Native host tools resolve bindings and prepare a single versioned
model representation for preview and players. This adds a cache and validation boundary,
but keeps source parsing, dependency resolution and offline conversion out of each player.

NovelTea owns the playback clock, occurrence identity, replacement rules and persistence.
Each prepared clip declares its evaluator and retains the original set of channels it writes.
The initial evaluator is Ozz, admitted under the C++ runtime dependency policy before its first
production linkage (including cross-target no-exceptions/no-RTTI evidence, Android build,
binary-size measurement, and full structural validation of inner archive contents prior to calling
Ozz's unchecked archive reader). Ozz's conversion can fill unwritten channels with rest values.
Applying those values indiscriminately would erase concurrent motion. For example, rotating a lid
must preserve a separate translation applied to the same lid.

We choose Ozz over a custom sparse glTF sampler in Model Foundation to avoid maintaining and
certifying two animation backends once skeletal animation, compression, blending, and IK arrive.
Host conversion adaptively resamples and verifies every source segment densely (all keyframe
timestamps, `t_k ± 1e-4 s` around every `STEP` boundary, analytic `CUBICSPLINE` extrema plus 16
interior samples per segment, and 16 interior samples per `LINEAR` quaternion span) against glTF
reference interpolation, enforcing `STEP` discontinuities within `<= 1e-4 s` and continuous sample
bounds of `<= 1e-3 m` translation, `<= 0.1 deg` rotation, and `<= 1e-3` scale (failing preparation
if a source curve cannot meet the bound). If Ozz fails dependency admission or fidelity
verification, a narrow sparse native evaluator remains the contingency behind the same pluggable
interface without changing authoring or playback contracts.

When ordinary Ozz half-float translation or scale keys cannot meet these
absolute tolerances, the converter may allocate a bounded auxiliary Ozz
track containing the low part of each split high/low vector. Sampling adds
the two interpolated vectors before returning the original authored channel.
The auxiliary track has no Model Node or playback ownership and the complete
reconstructed result must pass the same dense fidelity checks. Ordinary
clips retain their original single-track representation. The prepared clip
codec validates the correction mapping, archive dimensions and budgets before
Ozz deserialization.

Player templates advertise their compiled capabilities (`model-3d` and `model-3d-ozz`, alongside
future optional modules such as `model-3d-vrm`, `spine-2d`, and `live2d`). Reject a missing
evaluator before playback so preview, picking and runtime cannot silently disagree. Static models
can omit animation code. Future evaluators may add capabilities without imposing a skeletal pose
representation on every character presentation backend.

See [Models](../rendering/MODELS.md) for the current contract. The archived
[specification](../archive/plans/MODEL_FOUNDATION_SPEC.md) and
[model research](../archive/plans/MODEL_FORMAT_RESEARCH.md) hold the original decisions, conversion
trade-offs and the limits of the isolated build checks.
