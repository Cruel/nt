$input v_texcoord0, v_color0, v_texcoord1, v_texcoord2

#include "bgfx_shader.sh"
#include "active_text_style.sc"

SAMPLER2D(s_textAtlas, 0);

void main()
{
    float sample_value = texture2D(s_textAtlas, v_texcoord0).r;
    gl_FragColor = noveltea_active_text_style(sample_value, v_texcoord2.w, fwidth(sample_value), v_color0);
}
