$input v_texcoord0, v_color0, v_texcoord1, v_texcoord2
#include <bgfx_shader.sh>
#include "active_text_style.sc"
SAMPLER2D(s_textAtlas, 0);
uniform vec4 u_tint;
uniform vec4 u_amount;
void main()
{
    float sample_value = texture2D(s_textAtlas, v_texcoord0).r;
    vec3 color = mix(v_color0.rgb, u_tint.rgb, clamp(u_amount.x, 0.0, 1.0));
    gl_FragColor = noveltea_active_text_style(sample_value, v_texcoord2.w, fwidth(sample_value), vec4(color, v_color0.a * u_tint.a));
}
