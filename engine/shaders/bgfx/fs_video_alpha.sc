$input v_texcoord0, v_color0

#include "bgfx_shader.sh"
#include "noveltea_shader.sc"

SAMPLER2D(s_texColor, 0);
SAMPLER2D(s_videoAlpha, 1);
uniform vec4 u_outputPipeline;

void main()
{
    vec4 texel = texture2D(s_texColor, v_texcoord0);
    float mask = texture2D(s_videoAlpha, v_texcoord0).r;
    if (noveltea_output_is_linear_hdr(u_outputPipeline))
    {
        vec3 rgb = noveltea_srgb_to_linear(texel.rgb) * noveltea_srgb_to_linear(v_color0.rgb);
        gl_FragColor = noveltea_premultiply_alpha(vec4(rgb, texel.a * v_color0.a * mask));
    }
    else
    {
        vec4 color = v_color0 * texel;
        gl_FragColor = noveltea_premultiply_alpha(vec4(color.rgb, color.a * mask));
    }
}
