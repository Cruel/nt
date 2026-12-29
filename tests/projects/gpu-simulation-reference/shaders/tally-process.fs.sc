$input v_texcoord0
#include "bgfx_shader.sh"
#include "nt_particle_process.sh"

uniform vec4 u_spacing;
uniform vec4 u_lifetime;

// One dot per pool slot, so a picture counts how many particles were ever emitted.
NtParticle nt_particle_spawn(NtParticle particle)
{
    particle.position = nt_emitter_point(vec3(particle.index * u_spacing.x, 0.0, 0.0));
    particle.velocity = vec3_splat(0.0);
    particle.lifetime = u_lifetime.x;
    particle.scale = 1.0;
    return particle;
}

NtParticle nt_particle_step(NtParticle particle, float dt)
{
    particle.custom = particle.age;
    return particle;
}

void main()
{
    NtParticle particle = nt_particle_process(v_texcoord0);
    gl_FragData[0] = nt_particle_state0(particle);
    gl_FragData[1] = nt_particle_state1(particle);
    gl_FragData[2] = nt_particle_state2(particle);
}
