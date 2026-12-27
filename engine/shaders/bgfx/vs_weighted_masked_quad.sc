$input a_position, a_texcoord0, a_color0
$output v_texcoord0, v_color0, v_worldPos

#include "bgfx_shader.sh"
#define NOVELTEA_DEFORM_WEIGHTS
#include "noveltea_deformation.sc"

void main()
{
    vec2 position = a_position.xy + noveltea_deformation(a_texcoord0);
    gl_Position = mul(u_modelViewProj, vec4(position, 0.0, 1.0));
    v_texcoord0 = a_texcoord0;
    v_color0 = a_color0;
    v_worldPos = vec3(position, 0.0);
}
