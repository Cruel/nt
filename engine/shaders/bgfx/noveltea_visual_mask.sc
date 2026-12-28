#ifndef NOVELTEA_VISUAL_MASK_SC
#define NOVELTEA_VISUAL_MASK_SC

#ifdef NOVELTEA_VISUAL_MASK_3D
SAMPLER2D(s_visualMask, 11);
#else
SAMPLER2D(s_visualMask, 14);
#endif

// [0], [1]: rows from (artwork UV, 0, 1) or (position, 1) to mask UV. [2]: channel selector.
// [3]: x enabled, y invert, z threshold, w use position. [4]: x cutoff, y feather,
// w fade: one minus the opacity of a particle draw.
uniform highp vec4 u_visualMask[5];

float noveltea_visual_mask(vec2 artwork_uv, vec3 position)
{
    // A uniform branch: unmasked draws never fetch.
    if (u_visualMask[3].x < 0.5)
        return 1.0;
    highp vec4 coord = u_visualMask[3].w > 0.5 ? vec4(position, 1.0) : vec4(artwork_uv, 0.0, 1.0);
    highp vec2 uv = vec2(dot(u_visualMask[0], coord), dot(u_visualMask[1], coord));
    float value = dot(texture2D(s_visualMask, uv), u_visualMask[2]);
    // Outside the mask rectangle the raw sample is zero, before inversion.
    if (uv.x < 0.0 || uv.y < 0.0 || uv.x > 1.0 || uv.y > 1.0)
        value = 0.0;
    if (u_visualMask[3].y > 0.5)
        value = 1.0 - value;
    if (u_visualMask[3].z < 0.5)
        return value;
    float cutoff = u_visualMask[4].x;
    float feather = u_visualMask[4].y;
    if (feather <= 0.0)
        return value >= cutoff ? 1.0 : 0.0;
    float t = clamp((value - cutoff) / feather + 0.5, 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

#endif // NOVELTEA_VISUAL_MASK_SC
