$input a_position, a_texcoord0, a_color0, a_texcoord1, a_texcoord2
$output v_texcoord0, v_color0, v_texcoord1, v_texcoord2

#include "bgfx_shader.sh"
#include "active_text_effect_vertex.sc"

void main()
{
    vec3 position = a_position;
    float amount = sin(clamp(a_texcoord1.w, 0.0, 1.0) * 3.14159265);
    position.xy += (a_texcoord2.xy - vec2(0.5, 0.5)) * amount * 7.0;
    noveltea_text_vertex(position);
}
