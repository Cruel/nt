$input v_texcoord0, v_color0, v_texcoord1, v_texcoord2

#include "bgfx_shader.sh"
#include "active_text_style.sc"

SAMPLER2D(s_textAtlas, 0);
uniform vec4 u_time;

void main()
{
    float sample_value = texture2D(s_textAtlas, v_texcoord0).r;
    vec4 fill = v_color0;
    fill.a *= smoothstep(0.0, 0.35, u_time.x * 1.2 - v_texcoord1.y * 0.8) * v_texcoord1.w;
    gl_FragColor = noveltea_active_text_style(sample_value, v_texcoord2.w, fwidth(sample_value), fill);
}
