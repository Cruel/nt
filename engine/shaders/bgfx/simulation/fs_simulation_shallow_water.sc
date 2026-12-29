$input v_texcoord0

#include "bgfx_shader.sh"
#include "nt_particle_state.sh"
#include "simulation/simulation_inputs.sc"

SAMPLER2D(s_boundaryMask, 4);
uniform vec4 u_simParams;
uniform vec4 u_waveSpeed;
uniform vec4 u_damping;
uniform vec4 u_impulseStrength;
uniform vec4 u_rainRate;

float neighborHeight(vec2 uv, float centerHeight)
{
    return mix(centerHeight, texture2D(s_prevState0, uv).r, texture2D(s_boundaryMask, uv).r);
}

void main()
{
    vec2 uv = v_texcoord0;
    vec2 texel = u_simResolution.zw;
    vec2 state = texture2D(s_prevState0, uv).rg;
    float left = neighborHeight(uv - vec2(texel.x, 0.0), state.x);
    float right = neighborHeight(uv + vec2(texel.x, 0.0), state.x);
    float down = neighborHeight(uv - vec2(0.0, texel.y), state.x);
    float up = neighborHeight(uv + vec2(0.0, texel.y), state.x);
    float dt = u_simDeltaTime.x;
    float openWater = texture2D(s_boundaryMask, uv).r;
    float laplacian = left + right + down + up - 4.0 * state.x;
    float retention = exp(-max(u_damping.x, 0.0) * dt);
    // The damped update bounds the Courant number by sqrt(1 + retention) / 2.
    float courant = clamp(u_waveSpeed.x * dt, 0.0, 0.499 * sqrt(1.0 + retention));
    float velocity = (state.x - state.y) * retention;
    float impulse = simulationImpulse(uv) * u_impulseStrength.x;
    if (u_rainRate.x > 0.0)
    {
        // The integer hash gives one seed the same rain on every device.
        uvec2 cell = uvec2(uv * u_simResolution.xy);
        uint salt = uint(mod(u_simParams.z, 1048576.0));
        float random = nt_particle_hash(cell.x + (cell.y << 10u), uint(u_simParams.y), salt);
        impulse += 0.025 * (1.0 - step(u_rainRate.x * dt, random));
    }
    float nextHeight = openWater * (state.x + velocity + courant * courant * laplacian + impulse);
    // Screen-space derivatives may cover a pixel or a 2x2 block, so devices would disagree on the slope.
    vec2 gradient = 0.5 * vec2(right - left, up - down);
    gl_FragData[0] = vec4(nextHeight, openWater * state.x, openWater * gradient);
}
