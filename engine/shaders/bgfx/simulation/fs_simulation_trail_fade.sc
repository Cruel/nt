$input v_texcoord0

#include "bgfx_shader.sh"
#include "simulation/simulation_inputs.sc"

uniform vec4 u_decay;
uniform vec4 u_advection;
uniform vec4 u_diffusion;
uniform vec4 u_impulseStrength;

vec4 sampleTrail(vec2 uv)
{
    vec2 grid = uv * u_simResolution.xy - 0.5;
    vec2 lower = (floor(grid) + 0.5) * u_simResolution.zw;
    vec2 fraction = fract(grid);
    vec2 dx = vec2(u_simResolution.z, 0.0);
    vec2 dy = vec2(0.0, u_simResolution.w);
    return mix(mix(texture2D(s_prevState0, lower), texture2D(s_prevState0, lower + dx), fraction.x),
               mix(texture2D(s_prevState0, lower + dy), texture2D(s_prevState0, lower + dx + dy), fraction.x),
               fraction.y);
}

void main()
{
    float dt = u_simDeltaTime.x;
    vec2 uv = v_texcoord0 - u_advection.xy * dt * u_simResolution.zw;
    vec4 state = sampleTrail(uv);
    float diffusion = max(u_diffusion.x, 0.0);
    if (diffusion > 0.0)
    {
        vec2 dx = vec2(diffusion * u_simResolution.z, 0.0);
        vec2 dy = vec2(0.0, diffusion * u_simResolution.w);
        vec4 neighbors = sampleTrail(uv - dx) + sampleTrail(uv + dx)
                       + sampleTrail(uv - dy) + sampleTrail(uv + dy);
        state = mix(state, neighbors * 0.25, clamp(diffusion * dt, 0.0, 1.0));
    }
    float impulse = simulationImpulse(v_texcoord0) * u_impulseStrength.x;
    gl_FragData[0] = state * exp(-max(u_decay.x, 0.0) * dt) + vec4(impulse, 0.0, 0.0, 0.0);
}
