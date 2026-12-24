$input v_texcoord0, v_color0, v_worldPos, v_worldNormal, v_worldTangent

#include "bgfx_shader.sh"
#include "noveltea_3d_lighting.sc"

SAMPLER2D(s_baseColor, 0);
SAMPLER2D(s_metallicRoughness, 1);
SAMPLER2D(s_normal, 2);
SAMPLER2D(s_occlusion, 3);
SAMPLER2D(s_emissive, 4);
uniform vec4 u_baseColorFactor;
uniform vec4 u_pbrParams;
uniform vec4 u_emissiveFactor;

void main()
{
    vec2 uv = noveltea_3d_uv(v_texcoord0);
    vec4 base = texture2D(s_baseColor, uv) * v_color0 * u_baseColorFactor;
    vec4 mr = texture2D(s_metallicRoughness, uv);
    vec3 normal = normalize(v_worldNormal);
    vec3 tangent = normalize(v_worldTangent.xyz - normal * dot(normal, v_worldTangent.xyz));
    vec3 bitangent = cross(normal, tangent) * v_worldTangent.w;
    vec3 mapped = texture2D(s_normal, uv).xyz * 2.0 - 1.0;
    mapped.xy *= u_pbrParams.z;
    normal = normalize(tangent * mapped.x + bitangent * mapped.y + normal * mapped.z);
    normal = noveltea_3d_face_normal(normal, gl_FrontFacing);
    float occlusion = mix(1.0, texture2D(s_occlusion, uv).r, u_pbrParams.w);
    vec3 emissive = texture2D(s_emissive, uv).rgb * u_emissiveFactor.rgb * u_emissiveFactor.a;
    vec3 rgb = noveltea_eval_pbr_lighting(v_worldPos, normal, base.rgb,
                                         mr.b * u_pbrParams.x, mr.g * u_pbrParams.y, occlusion);
    gl_FragColor = noveltea_3d_output(noveltea_apply_tone_mapping(rgb + emissive, u_cameraWorldPos.w), base.a) *
        noveltea_visual_mask(v_texcoord0, v_worldPos);
}
