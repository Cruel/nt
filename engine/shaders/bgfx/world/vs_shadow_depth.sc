$input a_position, a_texcoord0, a_color0, a_indices, a_weight
$output v_texcoord0, v_color0

#include "bgfx_shader.sh"
#include "noveltea_3d_lighting.sc"

void main()
{
    gl_Position = mul(u_modelViewProj, vec4(noveltea_skin_position(noveltea_skin_rows(a_indices, a_weight), a_position), 1.0));
    v_texcoord0 = a_texcoord0;
    v_color0 = a_color0;
}
