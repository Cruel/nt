$input a_position, a_texcoord0, a_color0
$output v_texcoord0, v_color0, v_worldPos

#include "bgfx_shader.sh"
#define NOVELTEA_DEFORM_WEIGHTS
#include "noveltea_deformation.sc"

void main()
{
    vec3 displaced = a_position + noveltea_displacement(noveltea_artwork_uv(a_texcoord0));
    gl_Position = mul(u_modelViewProj, vec4(displaced, 1.0));
    v_texcoord0 = a_texcoord0;
    v_color0 = a_color0;
    v_worldPos = displaced;
}
