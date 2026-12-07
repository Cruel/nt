$input a_position, a_texcoord0, a_color0, a_texcoord1, a_texcoord2
$output v_texcoord0, v_color0, v_texcoord1, v_texcoord2

#include "bgfx_shader.sh"
#include "active_text_effect_vertex.sc"
uniform vec4 u_time;

void main()
{
    vec3 position = a_position;
    float phase = u_time.x * 35.0 + a_texcoord1.x * 2.3;
    position.xy += vec2(sin(phase), cos(phase * 1.37)) * 0.9;
    noveltea_text_vertex(position);
}
