$input a_position, a_texcoord0, a_color0
$output v_filterUv

#include "bgfx_shader.sh"

void main()
{
    gl_Position = mul(u_modelViewProj, vec4(a_position.xy, 0.0, 1.0));
    v_filterUv = a_texcoord0;
}
