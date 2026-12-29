$input v_texcoord0
#include <bgfx_shader.sh>

SAMPLER2D(s_prevState0, 0);
SAMPLER2D(s_source, 4);
uniform vec4 u_simDeltaTime;
uniform vec4 u_decay;
uniform vec4 u_deposit;

// The fade of simulation-trail-fade, fed by another field instead of impulses.
void main()
{
    float trail = texture2D(s_prevState0, v_texcoord0).r * exp(-u_decay.x * u_simDeltaTime.x);
    trail += abs(texture2D(s_source, v_texcoord0).r) * u_deposit.x * u_simDeltaTime.x;
    gl_FragData[0] = vec4(trail, 0.0, 0.0, 1.0);
}
