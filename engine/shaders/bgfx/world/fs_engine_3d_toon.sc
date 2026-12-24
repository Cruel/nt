$input v_texcoord0, v_color0, v_worldPos, v_worldNormal, v_worldTangent

#include "bgfx_shader.sh"
#include "noveltea_3d_lighting.sc"

SAMPLER2D(s_baseColor, 0);
SAMPLER2D(s_emissive, 4);
uniform vec4 u_baseColorFactor;
uniform vec4 u_shadowTint;
uniform vec4 u_toonBands;
uniform vec4 u_toonSpecRim;
uniform vec4 u_rimColor;
uniform vec4 u_emissiveFactor;

void main()
{
    vec2 uv = noveltea_3d_uv(v_texcoord0);
    vec4 base = texture2D(s_baseColor, uv) * v_color0 * u_baseColorFactor;
    vec3 emissive = texture2D(s_emissive, uv).rgb * u_emissiveFactor.rgb * u_emissiveFactor.a;
    vec3 normal = noveltea_3d_face_normal(v_worldNormal, gl_FrontFacing);
    vec3 rgb = noveltea_eval_toon_lighting(v_worldPos, normal, base.rgb,
                                          u_shadowTint.rgb, u_toonBands, u_toonSpecRim, u_rimColor.rgb);
    gl_FragColor = noveltea_3d_output(noveltea_apply_tone_mapping(rgb + emissive, u_cameraWorldPos.w), base.a) *
        noveltea_visual_mask(v_texcoord0, v_worldPos);
}
