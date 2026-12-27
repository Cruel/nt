#ifndef NOVELTEA_COLOR_GRADE_SC
#define NOVELTEA_COLOR_GRADE_SC

#include "noveltea_shader.sc"

// [0..3]: rows over straight RGBA. [4]: offsets.
// [5]: x enabled, y keep source alpha, z output opacity, w premultiplied source.
uniform vec4 u_colorGrade[6];
uniform vec4 u_outputPipeline;

// Straight RGBA in, premultiplied RGBA out. Transparent input stays empty.
// In HDR, straight linear RGB retains values above 1 while negative channels floor at 0.
highp vec4 noveltea_color_grade(highp vec4 straight_rgba, vec3 emission)
{
    if (straight_rgba.a <= 0.000001)
        return vec4_splat(0.0);
    highp vec4 graded = straight_rgba;
    if (u_colorGrade[5].x > 0.5)
        graded = vec4(dot(u_colorGrade[0], straight_rgba), dot(u_colorGrade[1], straight_rgba),
                      dot(u_colorGrade[2], straight_rgba), dot(u_colorGrade[3], straight_rgba)) +
                 u_colorGrade[4];
    if (noveltea_output_is_linear_hdr(u_outputPipeline))
    {
        graded.rgb = max(graded.rgb, vec3_splat(0.0));
        graded.rgb += graded.rgb * emission;
        graded.a = clamp(graded.a, 0.0, 1.0);
    }
    else
    {
        graded = clamp(graded, vec4_splat(0.0), vec4_splat(1.0));
    }
    graded.a = mix(graded.a, straight_rgba.a, u_colorGrade[5].y);
    return noveltea_premultiply_alpha(graded);
}

highp vec4 noveltea_color_grade(highp vec4 straight_rgba)
{
    return noveltea_color_grade(straight_rgba, vec3_splat(0.0));
}

#ifdef NOVELTEA_QUAD_EMISSION
SAMPLER2D(s_emissionMask, 12);
// Straight sRGB tint and strength, channel selector, then texture UV to artwork UV.
uniform highp vec4 u_emission[3];

vec3 noveltea_quad_emission(vec2 texcoord)
{
    if (!noveltea_output_is_linear_hdr(u_outputPipeline) || u_emission[0].a <= 0.0)
        return vec3_splat(0.0);
    highp vec2 uv = texcoord * u_emission[2].xy + u_emission[2].zw;
    float mask = dot(texture2D(s_emissionMask, uv), u_emission[1]);
    return noveltea_srgb_to_linear(u_emission[0].rgb) * (u_emission[0].a * mask);
}
#endif

#endif // NOVELTEA_COLOR_GRADE_SC
