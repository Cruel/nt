$input a_position
$output v_color0, v_texcoord0, v_particle, v_worldPos

#include "bgfx_shader.sh"
#include "nt_particle_draw.sh"

uniform vec4 u_dot;

void main()
{
    NtParticle particle = nt_particle_fetch(a_position.z);
    v_worldPos = nt_particle_corner(particle, a_position.xy, u_dot.xx, NT_PARTICLE_FIXED, 0.0);
    gl_Position = nt_particle_clip_position(particle, v_worldPos);
    v_texcoord0 = vec4(a_position.xy + 0.5, a_position.xy + 0.5);
    v_particle = vec4(nt_particle_normalized_age(particle), particle.age, particle.seed, particle.custom);
    // Seconds on both float tiers: age in red, lifetime in green, the age seen by the process in blue.
    v_color0 = vec4(particle.age / 8.0, particle.lifetime / 16.0, particle.custom / 8.0, 1.0);
}
