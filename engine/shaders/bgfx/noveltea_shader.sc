#ifndef NOVELTEA_SHADER_SC
#define NOVELTEA_SHADER_SC

highp vec4 noveltea_premultiply_alpha(highp vec4 straight_rgba)
{
    return vec4(straight_rgba.rgb * straight_rgba.a, straight_rgba.a);
}

highp vec4 noveltea_unpremultiply_alpha(highp vec4 premultiplied_rgba)
{
    if (premultiplied_rgba.a <= 0.000001)
        return vec4_splat(0.0);
    return vec4(premultiplied_rgba.rgb / premultiplied_rgba.a, premultiplied_rgba.a);
}

// Piecewise IEC 61966-2-1 sRGB transfer helpers.
vec3 noveltea_srgb_to_linear(vec3 srgb)
{
    vec3 c = max(srgb, vec3_splat(0.0));
    return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3_splat(2.4)),
               step(vec3_splat(0.04045), c));
}

vec3 noveltea_linear_to_srgb(highp vec3 linear_rgb)
{
    vec3 c = clamp(linear_rgb, vec3_splat(0.0), vec3_splat(1.0));
    return mix(c * 12.92, 1.055 * pow(c, vec3_splat(1.0 / 2.4)) - 0.055,
               step(vec3_splat(0.0031308), c));
}

// The compiler defines NOVELTEA_PARAM_LUT_STAGE only for Materials that declare a Curve or
// Gradient parameter, so other Materials keep that sampler stage.
#ifdef NOVELTEA_PARAM_LUT_STAGE
SAMPLER2D(s_paramLut, NOVELTEA_PARAM_LUT_STAGE);

// `param` is the parameter's packed uniform: (strip row V, minimum, maximum, active).
highp vec4 noveltea_param_lut_texel(highp vec4 param, highp float t)
{
    // Stops 0 and 1 sit on the first and last of the 128 texel centers.
    highp float u = (clamp(t, 0.0, 1.0) * 127.0 + 0.5) / 128.0;
    return param.y + (param.z - param.y) * texture2DLod(s_paramLut, vec2(u, param.x), 0.0);
}

highp float noveltea_sample_curve(highp vec4 param, highp float t)
{
    return param.w > 0.5 ? noveltea_param_lut_texel(param, t).x : 0.0;
}

// Returns straight-alpha linear-light RGBA.
highp vec4 noveltea_sample_gradient(highp vec4 param, highp float t)
{
    return param.w > 0.5 ? noveltea_param_lut_texel(param, t) : vec4_splat(0.0);
}
#endif

// `output_pipeline` is the renderer-owned `vec4 u_outputPipeline`.
// x: 0 SDR, 1 linear HDR. y: 1 when s_texColor already holds linear light (HDR only).
// z: 1 when the Blend Mode needs source RGB within [0, 1] (HDR Screen and Multiply). w: reserved.
bool noveltea_output_is_linear_hdr(vec4 output_pipeline)
{
    return output_pipeline.x > 0.5;
}

// Saturate only at a half-float boundary. Add blending can overflow even finite draws.
highp float noveltea_half_channel(highp float value)
{
    return value > 0.0 ? min(value, 65504.0) : 0.0;
}

highp vec3 noveltea_half_rgb(highp vec3 rgb)
{
    return vec3(noveltea_half_channel(rgb.r), noveltea_half_channel(rgb.g),
                noveltea_half_channel(rgb.b));
}

highp vec4 noveltea_draw_texel(highp vec4 texel, vec4 output_pipeline)
{
    if (output_pipeline.y > 0.5)
        texel.rgb = noveltea_half_rgb(texel.rgb);
    return texel;
}

// Shared Stage tone mapping curves: 0 = ACES, 1 = Reinhard, 2 = None.
// Squaring a bright input overflows mediump, so the curve needs highp.
highp vec3 noveltea_stage_tone_map(highp vec3 linear_rgb, float mode)
{
    highp vec3 c = max(linear_rgb, vec3_splat(0.0));
    if (mode < 0.5)
        return clamp((c * (2.51 * c + 0.03)) / (c * (2.43 * c + 0.59) + 0.14),
                     vec3_splat(0.0), vec3_splat(1.0));
    if (mode < 1.5)
        return c / (vec3_splat(1.0) + c);
    return c;
}

// Linear light from straight s_texColor RGB, decoding only display-referred sources. HDR only.
// A source whose RGB exceeds its alpha recovers huge straight values, so bound them before decoding.
highp vec3 noveltea_draw_texture_to_linear(highp vec3 straight_rgb, vec4 output_pipeline)
{
    return output_pipeline.y > 0.5 ? max(straight_rgb, vec3_splat(0.0))
                                   : noveltea_srgb_to_linear(min(straight_rgb, vec3_splat(1.0)));
}

// Bounding premultiplied RGB by alpha is the same as clamping straight RGB to 1.
highp vec4 noveltea_limit_blend_source(highp vec4 premultiplied, vec4 output_pipeline)
{
    if (!noveltea_output_is_linear_hdr(output_pipeline))
        return premultiplied;
    highp vec3 rgb = noveltea_half_rgb(premultiplied.rgb);
    if (output_pipeline.z > 0.5)
        rgb = min(rgb, vec3_splat(premultiplied.a));
    return vec4(rgb, premultiplied.a);
}

// Converts straight-alpha linear RGB to premultiplied output for the active output pipeline.
highp vec4 noveltea_output_from_linear(highp vec4 straight_linear_rgba, vec4 output_pipeline)
{
    float alpha = clamp(straight_linear_rgba.a, 0.0, 1.0);
    highp vec3 rgb = noveltea_output_is_linear_hdr(output_pipeline)
        ? max(straight_linear_rgba.rgb, vec3_splat(0.0))
        : noveltea_linear_to_srgb(straight_linear_rgba.rgb);
    return noveltea_limit_blend_source(noveltea_premultiply_alpha(vec4(rgb, alpha)), output_pipeline);
}

// Converts straight-alpha sRGB color to premultiplied output for the active output pipeline.
vec4 noveltea_output_from_srgb(vec4 straight_srgb_rgba, vec4 output_pipeline)
{
    float alpha = clamp(straight_srgb_rgba.a, 0.0, 1.0);
    highp vec3 rgb = noveltea_output_is_linear_hdr(output_pipeline)
        ? noveltea_srgb_to_linear(straight_srgb_rgba.rgb)
        : clamp(straight_srgb_rgba.rgb, vec3_splat(0.0), vec3_splat(1.0));
    return noveltea_limit_blend_source(noveltea_premultiply_alpha(vec4(rgb, alpha)), output_pipeline);
}

// `premultiplied_textures` is the renderer's `engine.premultiplied_textures` input.
// Returns 1.0 when the Material declares the texture at `stage` premultiplied.
float noveltea_texture_is_premultiplied(vec4 premultiplied_textures, float stage)
{
    float component = floor(stage * 0.25);
    vec4 selected = vec4_splat(1.0) -
        min(abs(vec4(0.0, 1.0, 2.0, 3.0) - vec4_splat(component)), vec4_splat(1.0));
    float bits = dot(premultiplied_textures, selected);
    float half_bits = bits / exp2(stage - component * 4.0 + 1.0);
    return step(0.499, fract(half_bits + 0.001));
}

// Straight RGBA for a color texel, however its stored bytes encode alpha.
vec4 noveltea_straight_texel(vec4 texel, vec4 premultiplied_textures, float stage)
{
    return noveltea_texture_is_premultiplied(premultiplied_textures, stage) > 0.5
        ? noveltea_unpremultiply_alpha(texel) : texel;
}

// A zero range denotes grayscale coverage; positive range denotes signed distance.
float noveltea_text_coverage(float atlas_value, float sdf_range, float sample_width)
{
    if (sdf_range <= 0.0)
        return atlas_value;
    float aa = max(sample_width * 0.5, 0.0001);
    return smoothstep(0.5 - aa, 0.5 + aa, atlas_value);
}

float noveltea_text_outline(float atlas_value, float sdf_range, float sample_width, float size)
{
    if (sdf_range <= 0.0 || size <= 0.0)
        return 0.0;
    float threshold = 0.5 - clamp(size, 0.0, 6.0) / (2.0 * sdf_range);
    float aa = clamp(sample_width * 0.5, 0.0001, 0.5 / sdf_range);
    return smoothstep(threshold - aa, threshold + aa, atlas_value);
}

float noveltea_text_glow(float atlas_value, float sdf_range, float radius)
{
    if (sdf_range <= 0.0 || radius <= 0.0)
        return 0.0;
    float threshold = 0.5 - clamp(radius, 0.0, 6.0) / (2.0 * sdf_range);
    return smoothstep(threshold, 0.5, atlas_value);
}

float noveltea_text_shadow(float atlas_value, float sdf_range, float sample_width, float softness)
{
    if (sdf_range <= 0.0)
        return atlas_value;
    float aa = max(sample_width * 0.5, clamp(softness, 0.0, 6.0) / (2.0 * sdf_range));
    aa = clamp(aa, 0.0001, 3.0 / sdf_range);
    return smoothstep(0.5 - aa, 0.5 + aa, atlas_value);
}

vec4 noveltea_text_over(vec4 foreground, vec4 background)
{
    return foreground + background * (1.0 - foreground.a);
}

// The atlas UV is the glyph tile itself. Never offset an atlas sample for shadow;
// offset the geometry instead. Positive params.w selects the shadow pass.
vec4 noveltea_text_style(float atlas_value, float sdf_range, float sample_width,
                         vec4 fill, vec4 outline, vec4 shadow, vec4 glow, vec4 params)
{
    if (params.w > 0.0)
    {
        shadow.a *= fill.a * noveltea_text_shadow(atlas_value, sdf_range, sample_width, params.w - 1.0);
        return noveltea_premultiply_alpha(shadow);
    }
    float opacity = fill.a;
    glow.a = clamp(glow.a * params.z, 0.0, 1.0) * opacity * noveltea_text_glow(atlas_value, sdf_range, params.y);
    outline.a *= opacity * noveltea_text_outline(atlas_value, sdf_range, sample_width, params.x);
    fill.a *= noveltea_text_coverage(atlas_value, sdf_range, sample_width);
    return noveltea_text_over(noveltea_premultiply_alpha(fill),
        noveltea_text_over(noveltea_premultiply_alpha(outline), noveltea_premultiply_alpha(glow)));
}

#endif // NOVELTEA_SHADER_SC
