$input v_texcoord0, v_color0

#include "bgfx_shader.sh"

SAMPLER2D(s_texColor, 0);

// Texel offsets need highp: GLES fragments default to mediump, too coarse for large surfaces.
// [0].xy: one source texel along the filtered axis. [0].zw: one across it, or 0 to read one row.
// [1]: radius in source texels, spacing between taps, first tap distance, center weight.
// [2]: UV limits of the filled source area.
uniform highp vec4 u_stageBlur[3];

highp vec4 blur_tap(highp vec2 uv)
{
    highp vec4 color = texture2DLod(s_texColor, clamp(uv + u_stageBlur[0].zw, u_stageBlur[2].xy, u_stageBlur[2].zw), 0.0);
    color += texture2DLod(s_texColor, clamp(uv - u_stageBlur[0].zw, u_stageBlur[2].xy, u_stageBlur[2].zw), 0.0);
    return min(color * 0.5, vec4_splat(65504.0));
}

// Gaussian with sigma = radius / 3, cut off at the radius.
highp float blur_weight(highp float offset, highp float radius)
{
    highp float x = 3.0 * offset / max(radius, 0.0001);
    return offset <= radius ? exp(-0.5 * x * x) : 0.0;
}

void main()
{
    highp float radius = u_stageBlur[1].x;
    highp float spacing = u_stageBlur[1].y;
    highp float total = u_stageBlur[1].w;
    highp vec4 color = blur_tap(v_texcoord0) * total;
    // Each step reads two neighboring texels per side through bilinear filtering.
    for (int i = 0; i < 128; ++i)
    {
        highp float inner = (u_stageBlur[1].z + 2.0 * float(i)) * spacing;
        if (inner > radius)
            break;
        highp float inner_weight = blur_weight(inner, radius);
        highp float outer_weight = blur_weight(inner + spacing, radius);
        highp float weight = inner_weight + outer_weight;
        highp vec2 offset = u_stageBlur[0].xy * (inner + spacing * outer_weight / weight);
        color += (blur_tap(v_texcoord0 + offset) + blur_tap(v_texcoord0 - offset)) * weight;
        total += 2.0 * weight;
    }
    gl_FragColor = color / max(total, 0.0001);
}
