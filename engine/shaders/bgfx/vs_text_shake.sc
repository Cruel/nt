$input a_position, a_texcoord0, a_color0, a_texcoord1, a_texcoord2
$output v_texcoord0, v_color0, v_texcoord1, v_texcoord2

#include "bgfx_shader.sh"
#include "active_text_effect_vertex.sc"
uniform vec4 u_time;

void main()
{
    vec3 position = a_position;
    float tick = floor(u_time.x * 18.0);
    float seed = a_texcoord1.x * 19.0 + tick * 7.0;
    position.xy += vec2(sin(seed * 2.3), cos(seed * 3.7)) * 2.5;
    noveltea_text_vertex(position);
}
