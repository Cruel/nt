# Resolve HDR within each Stage Output

Status: accepted design for [Internal HDR and Stage-Output Postprocess](../rendering/plans/PRESENTATION_ROADMAP.md#2-internal-hdr-color-pipeline--stage-output-postprocess), implemented by #958–#974.

One Camera can supply a luminous main view and an inexpensive monitor feed. Each
Stage Output therefore opts into HDR independently, on both Canvas and World.
Selecting a Material never changes the pipeline. Ordinary SDR outputs keep their
existing rendering path. A device without the required HDR capabilities uses
that path with a diagnostic and skips bloom.

An HDR output combines its draws in linear light. Bloom runs before one tone
mapping and sRGB conversion for the whole image. The Stage chooses the curve,
defaulting to none on Canvas and ACES in World. This qualifies the
[unlit guarantee in ADR 0015](0015-world3d-lighting-materials-and-shadows.md)
for HDR outputs. Unlit art and in-world Layouts still ignore lights, but share
the final curve with lit geometry. Preserving a separate curve per object after
transparent draws have blended would require keeping their contributions apart.
Authors can use a separate SDR output for color-critical artwork. Built-in
Engine3D shaders select the output path by uniform so a second camera does
not require a second compiled Material program per target variant.

The Stage Output Postprocess Chain receives the resolved, premultiplied SDR
image. Consumers share the finished image, including when a camera feed serves
as a Visual Mask. This keeps existing postprocess Materials usable and lets a
portrait cover a glow behind it without participating in its extraction.
Each transition endpoint keeps its own processed outputs. The existing world
and full-game-viewport Postprocess Effects retain their composition order and
their saved owners.

The chain is part of the Stage definition. Saving a second mutable stack would
require durable identities for outputs and passes even when only the shader
clock advances. Rebuild disposable realization from the authored chain and
its inputs. Include non-default declarations in the Save Contract and omit
defaults by coordinate space so unchanged Projects keep their existing hashes.

## Per-draw shader inputs

The Canvas implementation in [#964](https://github.com/Cruel/nt/issues/964)
amends the original reservation of `u_outputPipeline.yzw` in
[#957](https://github.com/Cruel/nt/issues/957) and [#959](https://github.com/Cruel/nt/issues/959).
The same shader can read either a display image or a linear group and draw it
with different Blend Modes. The pipeline alone cannot tell the shader whether
to decode the texture or limit the source before blending.

For HDR draws, `x` selects linear output, `y` marks an already linear source and
`z` requests the Screen or Multiply limit. Only `w` remains reserved at zero.
Every component is zero for SDR. The [shader contract](../engine/SHADER.md)
applies to built-in and authored scene fragments alike.

## Why bloom follows visible brightness

Extract bright regions after the scene has blended. This gives occlusion,
Visual Masks and transparent layers their usual influence on what glows.
An Emission Mask can brighten specific artwork, but a reflection of the
same brightness can also glow. Recovering emission alone would require
separate information at every pixel. Alpha already carries coverage,
another attachment would need compatible blending across all Blend Modes
on WebGL2, and replaying geometry would repeat deformation and visibility
work. A single color target keeps the same Material program usable across
the supported backends.

## Why halos contribute coverage

Camera feeds must work over an unknown backdrop and as Visual Masks. Their
SDR RGB channels cannot exceed alpha. Even a bright Add draw over empty
space therefore has a direct core limited by scene coverage. A zero-alpha
draw contributes neither a core nor a bloom source because premultiplication
has already removed its color. Nearby visible light can still bloom into
an empty pixel.

Use the brightest channel of the resolved halo as its coverage over the
uncovered fraction of each pixel. This is the least coverage that carries
the halo's color intact. Neutral glow leaves white backdrops white. Colored
glow can tint them because ordinary source-over attenuates the backdrop.
Keeping light purely additive over every later backdrop would require a
second contribution that existing SDR consumers cannot represent.
