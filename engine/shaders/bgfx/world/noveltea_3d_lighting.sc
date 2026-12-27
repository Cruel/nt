#ifndef NOVELTEA_3D_LIGHTING_SC
#define NOVELTEA_3D_LIGHTING_SC

#if BGFX_SHADER_TYPE_VERTEX
uniform mat4 u_worldTransform;
uniform mat4 u_normalMatrix;

// Stage 15 has one owner per program: a deformed plane is never skinned.
#ifdef NOVELTEA_DEFORM_WORLD
#define NOVELTEA_DEFORM_WEIGHTS
#include "noveltea_deformation.sc"
// xy: one grid interval in artwork UV. zw: plane size in local metres.
uniform highp vec4 u_deformGrid;
#else
uniform vec4 u_skinParams;
SAMPLER2D(s_skinMatrices, 15);
#endif

highp vec3 noveltea_safe_direction(highp vec3 v, highp vec3 fallback)
{
    highp float lengthSquared = dot(v, v);
    return lengthSquared > 1e-12 ? v * inversesqrt(lengthSquared) : fallback;
}

highp vec3 noveltea_safe_tangent(highp vec3 t, highp vec3 n)
{
    highp vec3 axis = abs(n.x) < 0.9 ? vec3(1.0, 0.0, 0.0) : vec3(0.0, 1.0, 0.0);
    return noveltea_safe_direction(t - n * dot(n, t),
        noveltea_safe_direction(axis - n * dot(n, axis), vec3(0.0, 0.0, 1.0)));
}

struct NtWorldVertex
{
    highp vec3 localPosition;
    highp vec3 position;
    highp vec3 normal;
    highp vec4 tangent;
};

// `n` and `t` are the unit Node-local frame at `localPosition`.
NtWorldVertex noveltea_3d_to_world(highp vec3 localPosition, highp vec3 n, highp vec3 t,
                                   highp float handedness)
{
    NtWorldVertex result;
    result.localPosition = localPosition;
    result.position = mul(u_worldTransform, vec4(localPosition, 1.0)).xyz;
    result.normal = noveltea_safe_direction(mul(u_normalMatrix, vec4(n, 0.0)).xyz, n);
    highp vec3 tangent = mul(u_worldTransform, vec4(t, 0.0)).xyz;
    tangent = noveltea_safe_tangent(tangent, result.normal);
    vec3 x = mul(u_worldTransform, vec4(1.0, 0.0, 0.0, 0.0)).xyz;
    vec3 y = mul(u_worldTransform, vec4(0.0, 1.0, 0.0, 0.0)).xyz;
    vec3 z = mul(u_worldTransform, vec4(0.0, 0.0, 1.0, 0.0)).xyz;
    result.tangent = vec4(tangent, handedness * (dot(cross(x, y), z) < 0.0 ? -1.0 : 1.0));
    return result;
}

#ifdef NOVELTEA_DEFORM_WORLD
// Slopes come from the neighboring grid points, one-sided at the borders. They are per metre, so
// the degeneracy threshold does not depend on the plane's size or density.
NtWorldVertex noveltea_3d_deformed_vertex(highp vec3 pos, highp vec3 normal, highp vec4 tangent,
                                          highp vec2 texcoord)
{
    highp vec2 uv = noveltea_artwork_uv(texcoord);
    highp vec2 lo = max(uv - u_deformGrid.xy, vec2_splat(0.0));
    highp vec2 hi = min(uv + u_deformGrid.xy, vec2_splat(1.0));
    highp vec2 run = (hi - lo) * u_deformGrid.zw;
    highp vec3 right = tangent.xyz + (noveltea_displacement(vec2(hi.x, uv.y))
                                      - noveltea_displacement(vec2(lo.x, uv.y))) / run.x;
    // Artwork V points down.
    highp vec3 up = cross(normal, tangent.xyz)
        - (noveltea_displacement(vec2(uv.x, hi.y)) - noveltea_displacement(vec2(uv.x, lo.y))) / run.y;
    highp vec3 facing = cross(right, up);
    highp float handedness = tangent.w;
    // A planar transform never leaves the plane. Mirrored artwork turns over its tangent frame, not
    // the side that faces the light.
    if (abs(u_deform[1].w - 1.0) < 0.5)
    {
        if (dot(facing, normal) < 0.0)
            handedness = -handedness;
        facing = normal;
    }
    highp vec3 n = noveltea_safe_direction(facing, normal);
    return noveltea_3d_to_world(pos + noveltea_displacement(uv), n, noveltea_safe_tangent(right, n),
                                handedness);
}
#else
struct NtSkinRows
{
    highp vec4 x;
    highp vec4 y;
    highp vec4 z;
};

NtSkinRows noveltea_skin_rows(highp vec4 indices, highp vec4 weights)
{
    NtSkinRows rows;
    rows.x = vec4(1.0, 0.0, 0.0, 0.0);
    rows.y = vec4(0.0, 1.0, 0.0, 0.0);
    rows.z = vec4(0.0, 0.0, 1.0, 0.0);
    if (u_skinParams.z < 0.5)
        return rows;
    rows.x = vec4_splat(0.0);
    rows.y = vec4_splat(0.0);
    rows.z = vec4_splat(0.0);
    for (int i = 0; i < 4; ++i)
    {
        highp float joint = floor(indices[i] * 255.0 + 0.5);
        highp float u = (joint * 3.0 + 0.5) * u_skinParams.y;
        highp vec2 uv = vec2(u, u_skinParams.x);
        rows.x += weights[i] * texture2DLod(s_skinMatrices, uv, 0.0);
        rows.y += weights[i] * texture2DLod(s_skinMatrices, uv + vec2(u_skinParams.y, 0.0), 0.0);
        rows.z += weights[i] * texture2DLod(s_skinMatrices, uv + vec2(2.0 * u_skinParams.y, 0.0), 0.0);
    }
    return rows;
}

highp vec3 noveltea_skin_position(NtSkinRows rows, highp vec3 position)
{
    highp vec4 p = vec4(position, 1.0);
    return vec3(dot(rows.x, p), dot(rows.y, p), dot(rows.z, p));
}

NtWorldVertex noveltea_3d_world_vertex(vec3 pos, vec3 normal, vec4 tangent,
                                      vec4 indices, vec4 weights)
{
    NtSkinRows skin = noveltea_skin_rows(indices, weights);
    highp vec3 sx = vec3(skin.x.x, skin.y.x, skin.z.x);
    highp vec3 sy = vec3(skin.x.y, skin.y.y, skin.z.y);
    highp vec3 sz = vec3(skin.x.z, skin.y.z, skin.z.z);
    highp float detSign = dot(cross(sx, sy), sz) < 0.0 ? -1.0 : 1.0;
    highp vec3 n = detSign * (cross(sy, sz) * normal.x + cross(sz, sx) * normal.y
                             + cross(sx, sy) * normal.z);
    n = noveltea_safe_direction(n, noveltea_safe_direction(normal, vec3(0.0, 0.0, 1.0)));
    highp vec3 st = sx * tangent.x + sy * tangent.y + sz * tangent.z;
    st = noveltea_safe_tangent(st, n);
    return noveltea_3d_to_world(noveltea_skin_position(skin, pos), n, st, tangent.w);
}
#endif
#else
#include "noveltea_color_grade.sc"
#define NOVELTEA_VISUAL_MASK_3D
#include "noveltea_visual_mask.sc"

uniform vec4 u_uvTransform;
uniform vec4 u_uvRotation;
uniform vec4 u_alphaParams;

vec2 noveltea_3d_uv(vec2 uv)
{
    vec2 p = uv * u_uvTransform.zw;
    vec2 cs = u_uvRotation.xy;
    return u_uvTransform.xy + vec2(cs.x * p.x - cs.y * p.y, cs.y * p.x + cs.x * p.y);
}

vec3 noveltea_3d_display_rgb(vec3 rgb)
{
    rgb = max(rgb, vec3_splat(0.0));
    return mix(rgb * 12.92, 1.055 * pow(rgb, vec3_splat(1.0 / 2.4)) - 0.055,
               step(vec3_splat(0.0031308), rgb));
}

// Grades straight color after shading, display-referred on SDR and linear on HDR outputs.
// Only Compositing enables it.
vec4 noveltea_3d_graded(vec3 rgb, float alpha)
{
    if (u_colorGrade[5].x > 0.5)
        return noveltea_limit_blend_source(noveltea_color_grade(vec4(rgb, alpha)) * u_colorGrade[5].z,
                                           u_outputPipeline);
    return noveltea_limit_blend_source(vec4(rgb * alpha, alpha), u_outputPipeline);
}

vec4 noveltea_3d_output(vec3 rgb, float alpha)
{
    // x: opaque=0, mask=1, blend=2; y: cutoff.
    if (u_alphaParams.x == 1.0 && alpha < u_alphaParams.y)
        discard;
    if (u_alphaParams.x < 2.0)
        alpha = 1.0;
    return noveltea_3d_graded(noveltea_output_is_linear_hdr(u_outputPipeline)
                                  ? max(rgb, vec3_splat(0.0)) : noveltea_3d_display_rgb(rgb),
                              alpha);
}

#if !defined(NOVELTEA_3D_UNLIT)
// bgfx defaults to clockwise front faces; the binder supplies the expected
// facing sign for double-sided geometry, including mirrored transforms. A magnitude of two states
// the visible side outright, for planes whose winding varies.
highp vec3 noveltea_3d_face_normal(highp vec3 normal, bool frontFacing)
{
    if (abs(u_alphaParams.w) > 1.5)
        return u_alphaParams.w > 0.0 ? normal : -normal;
    if (u_alphaParams.w != 0.0 && frontFacing != (u_alphaParams.w > 0.0))
        return -normal;
    return normal;
}

uniform vec4 u_cameraWorldPos;
uniform vec4 u_hemiSky;
uniform vec4 u_hemiGround;
uniform vec4 u_lightPosType[8];
uniform vec4 u_lightDirRange[8];
uniform vec4 u_lightColorIntensity[8];
uniform vec4 u_lightSpotShadow[8];
uniform mat4 u_shadowMatrices[3];
uniform vec4 u_shadowParams[3];
SAMPLER2D(s_shadowMap0, 12);
SAMPLER2D(s_shadowMap1, 13);
SAMPLER2D(s_shadowMap2, 14);

vec3 noveltea_apply_tone_mapping(vec3 linearRgb, float mode)
{
    // An HDR output applies the curve once, to the completed image.
    if (noveltea_output_is_linear_hdr(u_outputPipeline))
        return max(linearRgb, vec3_splat(0.0));
    return noveltea_stage_tone_map(linearRgb, mode);
}

highp float noveltea_shadow_depth(int index, highp vec2 uv)
{
    if (index == 0)
        return texture2D(s_shadowMap0, uv).r;
    if (index == 1)
        return texture2D(s_shadowMap1, uv).r;
    return texture2D(s_shadowMap2, uv).r;
}

highp float noveltea_sample_shadow_pcf(int shadowIndex, highp vec3 worldPos, highp vec3 worldNormal)
{
    if (shadowIndex < 0 || shadowIndex >= 3 || float(shadowIndex) >= u_hemiGround.w)
        return 1.0;
    highp vec4 params = u_shadowParams[shadowIndex];
    if (params.w < 0.5)
        return 1.0;
    highp vec4 projected = mul(u_shadowMatrices[shadowIndex],
                              vec4(worldPos + worldNormal * params.y, 1.0));
    if (projected.w <= 0.0)
        return 1.0;
    highp vec3 p = projected.xyz / projected.w;
    // Renderer supplies the clip-to-texture transform in the shadow matrix.
    if (any(lessThan(p, vec3_splat(0.0))) || any(greaterThan(p, vec3_splat(1.0))))
        return 1.0;
    highp float sum = 0.0;
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x)
        {
            highp vec2 uv = p.xy + vec2(float(x), float(y)) * params.z;
            sum += step(p.z - params.x, noveltea_shadow_depth(shadowIndex, uv));
        }
    return sum / 9.0;
}

struct NtDirectLight
{
    highp vec3 direction;
    highp vec3 radiance;
#if defined(NOVELTEA_MTOON_LIGHTING)
    highp vec3 unshadowedRadiance;
    highp float shadow;
#endif
};

NtDirectLight noveltea_3d_direct_light(int index, highp vec3 pos, highp vec3 normal)
{
    highp vec4 pt = u_lightPosType[index];
    highp vec4 dr = u_lightDirRange[index];
    vec4 ci = u_lightColorIntensity[index];
    highp vec4 ss = u_lightSpotShadow[index];
    NtDirectLight light;
    highp float attenuation = 1.0;
    // type: directional=0, point=1, spot=2; shadow index: -1 when absent.
    if (pt.w < 0.5)
        light.direction = -normalize(dr.xyz);
    else
    {
        highp vec3 delta = pt.xyz - pos;
        highp float distanceToLight = length(delta);
        light.direction = distanceToLight > 0.0 ? delta / distanceToLight : vec3_splat(0.0);
        highp float ratio = min(distanceToLight / dr.w, 1.0);
        highp float squared = ratio * ratio;
        highp float window = 1.0 - squared * squared;
        attenuation = window * window / max(distanceToLight * distanceToLight, 0.0001);
        if (pt.w > 1.5)
        {
            highp float cone = dot(-light.direction, normalize(dr.xyz));
            highp float falloff = ss.x <= ss.y ? step(ss.y, cone)
                                             : smoothstep(ss.y, ss.x, cone);
            attenuation *= falloff;
        }
    }
#if defined(NOVELTEA_MTOON_LIGHTING)
    light.unshadowedRadiance = ci.rgb * ci.w * attenuation;
    light.shadow = noveltea_sample_shadow_pcf(int(ss.z), pos, normal);
    light.radiance = light.unshadowedRadiance * light.shadow;
#else
    light.radiance = ci.rgb * ci.w * attenuation *
                     noveltea_sample_shadow_pcf(int(ss.z), pos, normal);
#endif
    return light;
}

vec3 noveltea_3d_hemisphere(vec3 normal)
{
    return mix(u_hemiGround.rgb, u_hemiSky.rgb, normal.y * 0.5 + 0.5);
}

highp vec3 noveltea_eval_pbr_lighting(highp vec3 pos, highp vec3 normal, highp vec3 baseColor,
                                    highp float metallic, highp float roughness, highp float occlusion)
{
    highp vec3 n = normalize(normal);
    highp vec3 v = normalize(u_cameraWorldPos.xyz - pos);
    highp float nv = max(dot(n, v), 0.0001);
    metallic = clamp(metallic, 0.0, 1.0);
    roughness = clamp(roughness, 0.045, 1.0);
    highp float a = roughness * roughness;
    highp float a2 = a * a;
    highp vec3 f0 = mix(vec3_splat(0.04), baseColor, metallic);
    highp vec3 result = noveltea_3d_hemisphere(n) * baseColor * (1.0 - metallic) * occlusion;
    for (int i = 0; i < 8; ++i)
    {
        if (float(i) >= u_hemiSky.w)
            break;
        NtDirectLight light = noveltea_3d_direct_light(i, pos, n);
        highp vec3 l = light.direction;
        highp vec3 h = normalize(v + l);
        highp float nl = max(dot(n, l), 0.0);
        highp float nh = max(dot(n, h), 0.0);
        highp float vh = max(dot(v, h), 0.0);
        highp float denom = nh * nh * (a2 - 1.0) + 1.0;
        highp float d = a2 / max(3.14159265 * denom * denom, 0.00000001);
        highp float gv = nl * sqrt(nv * nv * (1.0 - a2) + a2);
        highp float gl = nv * sqrt(nl * nl * (1.0 - a2) + a2);
        highp float visibility = 0.5 / max(gv + gl, 0.0001);
        highp vec3 f = f0 + (vec3_splat(1.0) - f0) * pow(1.0 - vh, 5.0);
        highp vec3 diffuse = (vec3_splat(1.0) - f) * (1.0 - metallic) * baseColor / 3.14159265;
        result += (diffuse + d * visibility * f) * light.radiance * nl;
    }
    return result;
}

vec3 noveltea_eval_toon_lighting(highp vec3 pos, highp vec3 normal, vec3 baseColor,
                                vec3 shadowTint, vec4 bands, vec4 specRim, vec3 rimColor)
{
    highp vec3 n = normalize(normal);
    highp vec3 v = normalize(u_cameraWorldPos.xyz - pos);
    vec3 result = noveltea_3d_hemisphere(n) * baseColor;
    float count = max(floor(bands.x + 0.5), 2.0) - 1.0;
    float softness = clamp(bands.z, 0.0001, 0.49);
    for (int i = 0; i < 8; ++i)
    {
        if (float(i) >= u_hemiSky.w)
            break;
        NtDirectLight light = noveltea_3d_direct_light(i, pos, n);
        float nl = max(dot(n, light.direction), 0.0);
        float level = clamp(nl * count, 0.0, count);
        float shade = min(floor(level) + smoothstep(bands.y - softness,
                                                   bands.y + softness, fract(level)), count) / count;
        float spec = pow(max(dot(n, normalize(v + light.direction)), 0.0), max(specRim.x, 1.0));
        float rim = pow(1.0 - clamp(dot(n, v), 0.0, 1.0), max(specRim.y, 0.001));
        result += light.radiance * (baseColor * mix(shadowTint, vec3_splat(1.0), shade)
                  + vec3_splat(bands.w * spec * step(0.0001, nl))
                  + rimColor * rim * specRim.z * mix(1.0, nl, clamp(specRim.w, 0.0, 1.0)));
    }
    return result;
}
#endif
#endif
#endif
