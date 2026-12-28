$input a_position
$output v_color0, v_texcoord0, v_particle, v_worldPos

#include "bgfx_shader.sh"
#include "nt_particle_draw.sh"

uniform vec4 u_size;

void main()
{
    NtParticle particle = nt_particle_fetch(a_position.z);
    v_worldPos = nt_particle_corner(particle, a_position.xy, u_size.xy, NT_PARTICLE_FIXED, 0.0);
    gl_Position = nt_particle_clip_position(particle, v_worldPos);
    v_texcoord0 = vec4_splat(0.0);
    v_particle = vec4_splat(0.0);
    // Both in seconds, whatever unit the pool stores.
    v_color0 = vec4(particle.age, particle.lifetime, 0.0, 1.0);
}
