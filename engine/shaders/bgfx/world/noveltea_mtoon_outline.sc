#ifndef NOVELTEA_MTOON_OUTLINE_SC
#define NOVELTEA_MTOON_OUTLINE_SC

#include "noveltea_mtoon_uv.sc"

SAMPLER2D(s_mtoonOutlineWidth, 9);
uniform vec4 u_mtoonPipeline;
uniform vec4 u_mtoonOutlineTime;
uniform vec4 u_mtoonOutlineUv;
uniform vec4 u_mtoonOutlineRotation;

// Clip position of the hull around an already deformed vertex.
highp vec4 noveltea_mtoon_outline_position(NtWorldVertex vertex, vec2 texcoord)
{
    highp vec2 uv = texcoord * u_mtoonOutlineUv.zw;
    highp vec2 cs = u_mtoonOutlineRotation.xy;
    uv = u_mtoonOutlineUv.xy + vec2(cs.x * uv.x - cs.y * uv.y, cs.y * uv.x + cs.x * uv.y);
    uv = noveltea_mtoon_animate_uv(texcoord,
        texture2DLod(s_mtoonUvMask, uv, 0.0).b, u_mtoonOutlineTime.x);
    uv *= u_mtoonOutlineUv.zw;
    uv = u_mtoonOutlineUv.xy + vec2(cs.x * uv.x - cs.y * uv.y, cs.y * uv.x + cs.x * uv.y);
    highp float width = u_mtoonPipeline.w * texture2DLod(s_mtoonOutlineWidth, uv, 0.0).g;
    highp vec4 clip = mul(u_viewProj, vec4(vertex.position, 1.0));
    // Perspective clip.w is the positive view depth; orthographic clip.w is one.
    if (u_mtoonPipeline.z > 1.5)
        width *= 2.0 * max(clip.w, 0.0) / max(abs(u_proj[1][1]), 0.00001);
    return mul(u_viewProj, vec4(vertex.position + vertex.normal * width, 1.0));
}

#endif // NOVELTEA_MTOON_OUTLINE_SC
