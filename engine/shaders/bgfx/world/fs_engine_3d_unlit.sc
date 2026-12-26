$input v_texcoord0, v_color0, v_worldPos, v_worldNormal, v_worldTangent

#include "bgfx_shader.sh"
#define NOVELTEA_3D_UNLIT
#include "noveltea_3d_lighting.sc"

SAMPLER2D(s_baseColor, 0);
SAMPLER2D(s_emissive, 4);
uniform vec4 u_baseColorFactor;
uniform vec4 u_emissiveFactor;

void main()
{
    vec2 uv = noveltea_3d_uv(v_texcoord0);
    vec4 base = texture2D(s_baseColor, uv) * v_color0 * u_baseColorFactor;
    if (u_alphaParams.z > 0.5)
    {
        // Straight sRGB artwork. HDR decodes the texel and the tint, like the 2D quads.
        vec3 rgb = base.rgb;
        if (noveltea_output_is_linear_hdr(u_outputPipeline))
            rgb = noveltea_srgb_to_linear(texture2D(s_baseColor, uv).rgb) *
                noveltea_srgb_to_linear(v_color0.rgb) * u_baseColorFactor.rgb;
        gl_FragColor = noveltea_3d_graded(rgb, base.a) *
        noveltea_visual_mask(v_texcoord0, v_worldPos);
        return;
    }
    vec3 emissive = texture2D(s_emissive, uv).rgb * u_emissiveFactor.rgb * u_emissiveFactor.a;
    gl_FragColor = noveltea_3d_output(base.rgb + emissive, base.a) *
        noveltea_visual_mask(v_texcoord0, v_worldPos);
}
