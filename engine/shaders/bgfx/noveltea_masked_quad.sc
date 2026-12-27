#include "bgfx_shader.sh"
#define NOVELTEA_QUAD_EMISSION
#include "noveltea_color_grade.sc"
#include "noveltea_visual_mask.sc"

SAMPLER2D(s_texColor, 0);
SAMPLER2D(s_videoAlpha, 13);

vec4 noveltea_masked_quad(vec2 texcoord, vec4 color, vec3 position)
{
    highp vec4 texel = noveltea_draw_texel(texture2D(s_texColor, texcoord), u_outputPipeline);
    bool graded = u_colorGrade[5].x > 0.5;
    bool premultiplied = u_colorGrade[5].w > 0.5;
    bool hdr = noveltea_output_is_linear_hdr(u_outputPipeline);
    if ((graded || hdr) && premultiplied)
        texel = noveltea_unpremultiply_alpha(texel);
    float coverage = texture2D(s_videoAlpha, texcoord).r;
    highp vec4 result;
    if (hdr)
    {
        highp vec3 rgb = noveltea_draw_texture_to_linear(texel.rgb, u_outputPipeline) *
            noveltea_srgb_to_linear(color.rgb);
        highp vec4 straight = vec4(rgb, texel.a * coverage);
        result = noveltea_color_grade(straight, noveltea_quad_emission(texcoord));
    }
    else if (graded)
        result = noveltea_color_grade(vec4(texel.rgb * color.rgb, texel.a * coverage));
    else if (premultiplied)
        result = vec4(texel.rgb * color.rgb, texel.a) * coverage;
    else
        result = noveltea_premultiply_alpha(vec4(texel.rgb * color.rgb, texel.a * coverage));
    result *= color.a * noveltea_visual_mask(texcoord, position);
    return noveltea_limit_blend_source(result, u_outputPipeline);
}
