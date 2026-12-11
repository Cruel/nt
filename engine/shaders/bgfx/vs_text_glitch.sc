$input a_position, a_texcoord0, a_color0, a_texcoord1, a_texcoord2
$output v_texcoord0, v_color0, v_texcoord1, v_texcoord2

#include "bgfx_shader.sh"
#include "active_text_effect_vertex.sc"
uniform vec4 u_time;

void main()
{
    vec3 position = a_position;
    float tick = floor(u_time.x * 12.0);
    float phase = sin(tick * 17.0 + a_texcoord1.x * 13.0);
    position.x += step(0.8, abs(phase)) * phase * 6.0 * (a_texcoord2.y < 0.5 ? -1.0 : 1.0);
    noveltea_text_vertex(position);
}
