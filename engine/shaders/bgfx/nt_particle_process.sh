#ifndef NOVELTEA_NT_PARTICLE_PROCESS_SH
#define NOVELTEA_NT_PARTICLE_PROCESS_SH

#include "nt_particle_state.sh"

SAMPLER2D(s_particleState0, 0);
SAMPLER2D(s_particleState1, 1);
SAMPLER2D(s_particleState2, 2);

uniform vec4 u_simDeltaTime;     // x: step in seconds.
uniform vec4 u_simResolution;    // Pool width, height and their inverses.
uniform vec4 u_simParams;        // Time in seconds, step index, seed, seconds per stored age unit.
uniform vec4 u_spawnWindow;      // First slot, spawn count, capacity, random salt of this step.
uniform mat4 u_emitterTransform; // Emitter space to simulation space.
uniform vec4 u_impulsePos[8];    // Simulation-space center, radius.
uniform vec4 u_impulseDir[8];    // Direction, signed strength.
uniform vec4 u_impulseCount;

// The Material defines these two hooks after including this file.
NtParticle nt_particle_spawn(NtParticle particle);
NtParticle nt_particle_step(NtParticle particle, float dt);

vec3 nt_emitter_point(vec3 position)
{
    return mul(u_emitterTransform, vec4(position, 1.0)).xyz;
}

vec3 nt_emitter_vector(vec3 direction)
{
    return mul(u_emitterTransform, vec4(direction, 0.0)).xyz;
}

// Explicit level 0: implicit derivatives do not exist in compute. Outside the mask returns `outside`.
#define nt_particle_mask(_sampler, _uv, _outside) \
    (nt_inside_unit_square(_uv) ? texture2DLod(_sampler, _uv, 0.0) : vec4_splat(_outside))

bool nt_inside_unit_square(vec2 uv)
{
    return uv.x >= 0.0 && uv.y >= 0.0 && uv.x <= 1.0 && uv.y <= 1.0;
}

// Velocity change from this step's Spatial Impulses. A zero direction pushes away from the center.
vec3 nt_particle_impulse(vec3 position)
{
    vec3 change = vec3_splat(0.0);
    int count = int(clamp(u_impulseCount.x, 0.0, 8.0));
    for (int i = 0; i < count; ++i)
    {
        vec3 offset = position - u_impulsePos[i].xyz;
        float distance_to_center = length(offset);
        float falloff = max(1.0 - distance_to_center / max(u_impulsePos[i].w, 0.000001), 0.0);
        vec3 direction = u_impulseDir[i].xyz;
        if (dot(direction, direction) < 0.000001)
            direction = offset / max(distance_to_center, 0.000001);
        change += direction * (u_impulseDir[i].w * falloff);
    }
    return change;
}

// Floats hold integers exactly up to 2^24.
uint nt_particle_salt(float value)
{
    return uint(mod(value, 16777216.0));
}

// Runs the hooks for the slot at `uv`. The result belongs in nt_particle_state0() to
// nt_particle_state2(), written to gl_FragData[0] to gl_FragData[2].
NtParticle nt_particle_process(vec2 uv)
{
    vec2 texel = floor(uv * u_simResolution.xy);
    float index = texel.x + texel.y * u_simResolution.x;
    vec2 center = (texel + vec2_splat(0.5)) * u_simResolution.zw;
    NtParticle particle = nt_particle_unpack(texture2DLod(s_particleState0, center, 0.0),
                                             texture2DLod(s_particleState1, center, 0.0),
                                             texture2DLod(s_particleState2, center, 0.0),
                                             index, u_simParams.w);
    float capacity = max(u_spawnWindow.z, 1.0);
    float offset = index - u_spawnWindow.x;
    if (offset < 0.0)
        offset += capacity;
    if (index < capacity && offset < u_spawnWindow.y)
    {
        particle.position = nt_emitter_point(vec3_splat(0.0));
        particle.age = 0.0;
        particle.velocity = vec3_splat(0.0);
        particle.lifetime = 1.0;
        particle.rotation = 0.0;
        particle.scale = 1.0;
        // Multiples of 1/2048 survive half-float storage exactly.
        particle.seed = floor(nt_particle_hash(uint(index), nt_particle_salt(u_spawnWindow.w),
                                               nt_particle_salt(u_simParams.z)) * 2048.0) / 2048.0;
        particle.custom = 0.0;
        particle = nt_particle_spawn(particle);
    }
    else if (index < capacity && nt_particle_alive(particle))
    {
        particle.age += u_simDeltaTime.x;
        if (nt_particle_alive(particle))
            particle = nt_particle_step(particle, u_simDeltaTime.x);
    }
    else
    {
        particle.lifetime = 0.0;
    }
    return particle;
}

// Nearest half float. Writing the raw value may truncate it, and then a step smaller than the
// spacing of the format would never move a particle.
vec3 nt_particle_half(vec3 value)
{
    vec3 spacing = exp2(floor(log2(max(abs(value), vec3_splat(0.00006103515625)))) -
                        vec3_splat(10.0));
    return floor(value / spacing + vec3_splat(0.5)) * spacing;
}

// Only a half-float pool stores its age in another unit than seconds.
vec3 nt_particle_encode_vector(vec3 value)
{
    return nt_particle_age_unit(u_simParams.w) != 1.0 ? nt_particle_half(value) : value;
}

vec4 nt_particle_state0(NtParticle particle)
{
    return vec4(nt_particle_encode_vector(particle.position), nt_particle_encode_age(particle.age, u_simParams.w));
}

vec4 nt_particle_state1(NtParticle particle)
{
    return vec4(nt_particle_encode_vector(particle.velocity), particle.lifetime);
}

vec4 nt_particle_state2(NtParticle particle)
{
    return vec4(particle.rotation, particle.scale, particle.seed, particle.custom);
}

#endif // NOVELTEA_NT_PARTICLE_PROCESS_SH
