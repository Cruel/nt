$input v_color0, v_texcoord0, v_particle, v_worldPos

#include "bgfx_shader.sh"
#include "nt_particle_draw.sh"

void main()
{
    gl_FragColor = nt_particle_output(v_color0, v_texcoord0.zw, v_worldPos);
}
