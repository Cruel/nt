#ifndef NOVELTEA_HDR_RESOLVE_SC
#define NOVELTEA_HDR_RESOLVE_SC

#include "noveltea_shader.sc"

highp vec3 noveltea_hdr_resolve_display(highp vec3 linear_rgb, float mode)
{
    return noveltea_linear_to_srgb(noveltea_stage_tone_map(linear_rgb, mode));
}

// Premultiplied linear scene plus bloom to premultiplied SDR. The brightest halo channel
// supplies the coverage of the uncovered fraction, so 0 <= RGB <= A <= 1.
vec4 noveltea_hdr_resolve(highp vec4 scene, highp vec3 bloom, float mode)
{
    highp float a = clamp(scene.a, 0.0, 1.0);
    highp vec3 S = max(scene.rgb, vec3_splat(0.0));
    highp vec3 C = a > 0.000001 ? (S / a) : vec3_splat(0.0);
    highp vec3 H = noveltea_hdr_resolve_display(bloom, mode);
    highp float h = max(H.r, max(H.g, H.b));
    highp float A = clamp(a + (1.0 - a) * h, 0.0, 1.0);
    highp vec3 rgb = clamp(a * noveltea_hdr_resolve_display(C + bloom, mode) + (1.0 - a) * H,
                           vec3_splat(0.0), vec3_splat(A));
    return vec4(rgb, A);
}

#endif // NOVELTEA_HDR_RESOLVE_SC
