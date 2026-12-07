$input v_texcoord0, v_color0, v_texcoord1, v_texcoord2

#include "bgfx_shader.sh"
#include "active_text_style.sc"

SAMPLER2D(s_textAtlas, 0);
uniform vec4 u_time;

void main()
{
    float sample_value = texture2D(s_textAtlas, v_texcoord0).r;
    vec4 glow = u_textStyleGlow;
    vec4 params = u_textStyleParams;
    if (params.y <= 0.0) { glow = vec4(1.0, 0.72, 0.25, 0.8); params.y = 5.0; params.z = 1.0; }
    params.z *= 0.6 + 0.4 * sin(u_time.x * 4.0 - v_texcoord1.x * 0.2);
    gl_FragColor = noveltea_text_style(sample_value, v_texcoord2.w, fwidth(sample_value), v_color0,
        u_textStyleOutline, u_textStyleShadow, glow, params);
}
