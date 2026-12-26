$input v_texcoord0, v_color0

#include "bgfx_shader.sh"
#include "noveltea_shader.sc"

SAMPLER2D(s_texColor, 0);
uniform vec4 u_outputPipeline;

void main()
{
    vec4 texel = texture2D(s_texColor, v_texcoord0);
    if (noveltea_output_is_linear_hdr(u_outputPipeline))
    {
        vec4 straight = noveltea_unpremultiply_alpha(texel);
        vec3 rgb = noveltea_draw_texture_to_linear(straight.rgb, u_outputPipeline) *
            noveltea_srgb_to_linear(v_color0.rgb);
        gl_FragColor = noveltea_limit_blend_source(
            noveltea_premultiply_alpha(vec4(rgb, straight.a * v_color0.a)), u_outputPipeline);
    }
    else
    {
        gl_FragColor = vec4(texel.rgb * v_color0.rgb * v_color0.a, texel.a * v_color0.a);
    }
}
