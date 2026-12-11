$input a_position, a_normal, a_color0
$output v_color0, v_normal

#include <bgfx_shader.sh>

void main()
{
    gl_Position = mul(u_modelViewProj, vec4(a_position, 1.0));
    // The renderer supplies camera-space normals. Model transforms place each
    // output's clip coordinates in the shared depth-cleared viewport.
    v_normal = a_normal;
    v_color0 = a_color0;
}
