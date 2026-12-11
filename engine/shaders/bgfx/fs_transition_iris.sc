$input v_texcoord0

#include "bgfx_shader.sh"

SAMPLER2D(s_source, 0);
SAMPLER2D(s_target, 1);
uniform vec4 u_progress;

void main()
{
    float progress = clamp(u_progress.x, 0.0, 1.0);
    float weight = step(length(v_texcoord0 - vec2(0.5, 0.5)) / 0.70710678, progress);
    weight = progress <= 0.0 ? 0.0 : (progress >= 1.0 ? 1.0 : weight);
    gl_FragColor = mix(texture2D(s_source, v_texcoord0), texture2D(s_target, v_texcoord0), weight);
}
