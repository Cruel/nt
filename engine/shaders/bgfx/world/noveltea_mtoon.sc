#include "noveltea_mtoon_uv.sc"

SAMPLER2D(s_baseColor, 0);
SAMPLER2D(s_normal, 2);
SAMPLER2D(s_emissive, 4);
SAMPLER2D(s_mtoonShade, 5);
SAMPLER2D(s_mtoonShadingShift, 6);
SAMPLER2D(s_mtoonMatcap, 7);
SAMPLER2D(s_mtoonRim, 8);
SAMPLER2D(s_mtoonOutlineWidth, 9);

uniform vec4 u_baseColorFactor;
uniform vec4 u_emissiveFactor;
uniform vec4 u_mtoonShadeColor;
uniform vec4 u_mtoonShading;
uniform vec4 u_mtoonMatcapColor;
uniform vec4 u_mtoonRimColor;
uniform vec4 u_mtoonRimParams;
uniform vec4 u_mtoonOutlineColor;
uniform vec4 u_mtoonPipeline;
// elapsed seconds, outline pass, shift map present, matcap present
uniform vec4 u_mtoonState;
uniform mat4 u_mtoonView;

highp vec3 noveltea_mtoon_direction(highp vec3 value, highp vec3 fallback)
{
    highp float squared = dot(value, value);
    return squared > 1e-12 ? value * inversesqrt(squared) : fallback;
}

void main()
{
    // VRMC_materials_mtoon applies animation before KHR_texture_transform.
    highp vec2 uv = noveltea_3d_uv(noveltea_mtoon_animate_uv(v_texcoord0,
        texture2D(s_mtoonUvMask, noveltea_3d_uv(v_texcoord0)).b, u_mtoonState.x));
    vec4 base = texture2D(s_baseColor, uv) * u_baseColorFactor * v_color0;
    vec3 shade = texture2D(s_mtoonShade, uv).rgb * u_mtoonShadeColor.rgb;
    highp vec3 n = noveltea_mtoon_direction(v_worldNormal, vec3(0.0, 0.0, 1.0));
    highp vec3 tangent = noveltea_mtoon_direction(
        v_worldTangent.xyz - n * dot(n, v_worldTangent.xyz), vec3(1.0, 0.0, 0.0));
    highp vec3 mapped = texture2D(s_normal, uv).xyz * 2.0 - 1.0;
    mapped.xy *= u_mtoonRimParams.w;
    n = noveltea_mtoon_direction(tangent * mapped.x
        + cross(n, tangent) * v_worldTangent.w * mapped.y + n * mapped.z, n);
    if (u_mtoonState.y < 0.5)
        n = noveltea_3d_face_normal(n, gl_FrontFacing);
    highp float shift = u_mtoonShading.x +
        u_mtoonShading.y * texture2D(s_mtoonShadingShift, uv).r * u_mtoonState.z;
    highp float feather = max(1.0 - clamp(u_mtoonShading.z, 0.0, 1.0), 0.00001);
    vec3 illumination = mix(noveltea_3d_hemisphere(n),
        (u_hemiSky.rgb + u_hemiGround.rgb) * 0.5, clamp(u_mtoonShading.w, 0.0, 1.0));
    vec3 rgb = illumination * base.rgb;
    for (int i = 0; i < 8; ++i)
    {
        if (float(i) >= u_hemiSky.w)
            break;
        NtDirectLight light = noveltea_3d_direct_light(i, v_worldPos, n);
        highp float grade = clamp((dot(n, light.direction) + shift + feather) /
                                  (2.0 * feather), 0.0, 1.0);
        grade *= light.shadow;
        rgb += mix(shade, base.rgb, grade) * light.unshadowedRadiance;
        illumination += light.radiance;
    }

    highp vec3 v = noveltea_mtoon_direction(u_cameraWorldPos.xyz - v_worldPos,
                                           vec3(0.0, 0.0, 1.0));
    highp vec3 viewNormal = mul(u_mtoonView, vec4(n, 0.0)).xyz;
    highp vec3 viewDirection = mul(u_mtoonView, vec4(v, 0.0)).xyz;
    highp vec3 right = noveltea_mtoon_direction(cross(vec3(0.0, 1.0, 0.0), viewDirection),
                                               vec3(1.0, 0.0, 0.0));
    highp vec3 up = cross(viewDirection, right);
    highp vec2 matcapUv = vec2(dot(viewNormal, right), -dot(viewNormal, up)) * 0.495 + 0.5;
    vec3 matcap = texture2D(s_mtoonMatcap, matcapUv).rgb * u_mtoonMatcapColor.rgb * u_mtoonState.w;
    highp float fresnelBase = clamp(1.0 - dot(n, v) + u_mtoonRimParams.y, 0.0, 1.0);
    highp float power = max(u_mtoonRimParams.x, 0.0);
    highp float fresnel = power == 0.0 ? 1.0 : pow(fresnelBase, power);
    vec3 rim = (matcap + u_mtoonRimColor.rgb * fresnel) * texture2D(s_mtoonRim, uv).rgb;
    rgb += rim * mix(vec3_splat(1.0), illumination, clamp(u_mtoonRimParams.z, 0.0, 1.0));
    rgb += texture2D(s_emissive, uv).rgb * u_emissiveFactor.rgb * u_emissiveFactor.a;
    highp float coverage = 1.0;
    if (u_mtoonState.y > 0.5)
    {
        highp float width = u_mtoonPipeline.w * texture2D(s_mtoonOutlineWidth, uv).g;
        // World-space hulls become intermittent below a pixel. Screen widths are intentional.
        if (u_mtoonPipeline.z < 1.5)
        {
            highp float pixels = width * 0.5 * u_viewRect.w * abs(u_proj[1][1]) * gl_FragCoord.w;
            coverage = smoothstep(0.2, 1.0, pixels);
        }
        if (u_mtoonPipeline.z < 0.5 || width <= 0.0 || coverage <= 0.0)
            discard;
        rgb = u_mtoonOutlineColor.rgb *
            mix(vec3_splat(1.0), rgb, clamp(u_mtoonOutlineColor.a, 0.0, 1.0));
    }
    gl_FragColor = coverage * noveltea_3d_output(noveltea_apply_tone_mapping(rgb, u_cameraWorldPos.w), base.a) *
        noveltea_visual_mask(v_texcoord0, v_worldPos);
}
