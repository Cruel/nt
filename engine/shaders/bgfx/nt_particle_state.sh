#ifndef NOVELTEA_NT_PARTICLE_STATE_SH
#define NOVELTEA_NT_PARTICLE_STATE_SH

// The renderer packs this into three vec4 attachments:
// (position, age), (velocity, lifetime), (rotation, scale, seed, custom).
struct NtParticle
{
    vec3 position; // Simulation space: emitter-local or world.
    float age;     // Seconds.
    vec3 velocity; // Units per second.
    float lifetime; // Seconds. Zero or less is dead.
    float rotation; // Radians.
    float scale;
    float seed;   // Random value in [0, 1), fixed for the particle's life.
    float custom; // Free for the author, for example a flipbook frame.
    float index;  // Pool slot. Read-only: it is never stored.
};

bool nt_particle_alive(NtParticle particle)
{
    return particle.lifetime > 0.0 && particle.age < particle.lifetime;
}

float nt_particle_normalized_age(NtParticle particle)
{
    return clamp(particle.age / max(particle.lifetime, 0.000001), 0.0, 1.0);
}

float nt_particle_hash(uint a, uint b, uint c)
{
    uint h = a * 747796405u + b * 2891336453u + c * 1664525u + 1013904223u;
    h = ((h >> ((h >> 28u) + 4u)) ^ h) * 277803737u;
    h = (h >> 22u) ^ h;
    h = h * 747796405u + 2891336453u;
    h = ((h >> ((h >> 28u) + 4u)) ^ h) * 277803737u;
    h = (h >> 22u) ^ h;
    return float(h >> 8u) / 16777216.0;
}

// Random value in [0, 1) that stays the same for one particle and channel in every stage.
float nt_particle_random(NtParticle particle, float channel)
{
    return nt_particle_hash(uint(particle.index), uint(particle.seed * 2048.0 + 0.5), uint(channel));
}

// Age is stored in units of `age_unit` seconds. Half-float pools store whole ticks, which stay
// exact up to 2048, because adding a small time step to seconds would stall.
float nt_particle_age_unit(float age_unit)
{
    return age_unit > 0.0 ? age_unit : 1.0;
}

float nt_particle_encode_age(float seconds, float age_unit)
{
    float unit = nt_particle_age_unit(age_unit);
    float stored = seconds / unit;
    float tick = floor(stored + 0.5);
    // Half conversion may truncate, so a tick must not land just below its integer.
    return unit != 1.0 && abs(stored - tick) < 0.01 ? tick : stored;
}

NtParticle nt_particle_unpack(vec4 state0, vec4 state1, vec4 state2, float index, float age_unit)
{
    NtParticle particle;
    particle.position = state0.xyz;
    particle.age = state0.w * nt_particle_age_unit(age_unit);
    particle.velocity = state1.xyz;
    particle.lifetime = state1.w;
    particle.rotation = state2.x;
    particle.scale = state2.y;
    particle.seed = state2.z;
    particle.custom = state2.w;
    particle.index = index;
    return particle;
}

#endif // NOVELTEA_NT_PARTICLE_STATE_SH
