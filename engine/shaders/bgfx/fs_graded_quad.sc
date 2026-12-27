$input v_texcoord0, v_color0

#include "bgfx_shader.sh"
#define NOVELTEA_QUAD_EMISSION
#include "noveltea_color_grade.sc"

SAMPLER2D(s_texColor, 0);
SAMPLER2D(s_videoAlpha, 13);

void main()
{
    highp vec4 texel = noveltea_draw_texel(texture2D(s_texColor, v_texcoord0), u_outputPipeline);
    if (u_colorGrade[5].w > 0.5)
        texel = noveltea_unpremultiply_alpha(texel);
    texel.a *= texture2D(s_videoAlpha, v_texcoord0).r;
    highp vec3 rgb = noveltea_output_is_linear_hdr(u_outputPipeline)
        ? noveltea_draw_texture_to_linear(texel.rgb, u_outputPipeline) *
            noveltea_srgb_to_linear(v_color0.rgb)
        : texel.rgb * v_color0.rgb;
    // Vertex alpha is output opacity, which follows the Color Matrix.
    highp vec4 graded = noveltea_color_grade(vec4(rgb, texel.a), noveltea_quad_emission(v_texcoord0));
    gl_FragColor = noveltea_limit_blend_source(graded * v_color0.a, u_outputPipeline);
}
