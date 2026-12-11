$input v_texcoord0, v_color0, v_texcoord1, v_texcoord2
#include <bgfx_shader.sh>
#include "active_text_style.sc"
SAMPLER2D(s_textAtlas, 0);
SAMPLER2D(s_pattern, 1);
void main()
{
    float coverage = texture2D(s_textAtlas, v_texcoord0).r;
    vec3 tint = texture2D(s_pattern, vec2(0.5, 0.5)).rgb;
    gl_FragColor = noveltea_active_text_style(coverage, v_texcoord2.w, fwidth(coverage), vec4(tint, v_color0.a));
}
