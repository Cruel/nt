$input v_texcoord0

#include "bgfx_shader.sh"
#include "nt_particle_process.sh"

uniform vec4 u_lifetime; // Lifetime at spawn, then from an age of 0.25 seconds (0 keeps it).
uniform vec4 u_direction;
uniform vec4 u_speed;

NtParticle nt_particle_spawn(NtParticle particle)
{
    particle.lifetime = u_lifetime.x;
    particle.velocity = nt_emitter_vector(u_direction.xyz) * u_speed.x;
    return particle;
}

NtParticle nt_particle_step(NtParticle particle, float dt)
{
    if (u_lifetime.y > 0.0 && particle.age >= 0.25)
        particle.lifetime = u_lifetime.y;
    particle.custom = particle.age;
    particle.position += particle.velocity * dt;
    return particle;
}

void main()
{
    NtParticle particle = nt_particle_process(v_texcoord0);
    gl_FragData[0] = nt_particle_state0(particle);
    gl_FragData[1] = nt_particle_state1(particle);
    gl_FragData[2] = nt_particle_state2(particle);
}
