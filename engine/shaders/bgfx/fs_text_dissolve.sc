$input v_texcoord0, v_color0, v_texcoord1, v_texcoord2

#include "bgfx_shader.sh"
#include "active_text_style.sc"

SAMPLER2D(s_textAtlas, 0);

void main()
{
    float sample_value = texture2D(s_textAtlas, v_texcoord0).r;
    vec2 cell = floor(v_texcoord2.xy * 18.0);
    float noise = fract(sin(dot(cell, vec2(12.9898, 78.233)) + v_texcoord1.x * 3.1) * 43758.5453);
    vec4 fill = v_color0;
    fill.a *= step(noise, v_texcoord1.w);
    gl_FragColor = noveltea_active_text_style(sample_value, v_texcoord2.w, fwidth(sample_value), fill);
}
