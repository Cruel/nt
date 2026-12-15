#ifndef NOVELTEA_MTOON_UV_SC
#define NOVELTEA_MTOON_UV_SC

uniform vec4 u_mtoonUvAnimation;
SAMPLER2D(s_mtoonUvMask, 10);

highp vec2 noveltea_mtoon_animate_uv(highp vec2 uv, highp float mask, highp float elapsed)
{
    highp vec3 motion = u_mtoonUvAnimation.xyz * elapsed * mask;
    highp float c = cos(motion.z);
    highp float s = sin(motion.z);
    highp vec2 p = uv - vec2_splat(0.5);
    return vec2(c * p.x + s * p.y, -s * p.x + c * p.y) + vec2_splat(0.5) + motion.xy;
}

#endif
