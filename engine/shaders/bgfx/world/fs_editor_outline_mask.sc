$input v_texcoord0, v_color0

#include "bgfx_shader.sh"

SAMPLER2D(s_texColor, 0);
uniform vec4 u_editorMask;

void main()
{
    float threshold = u_editorMask.x < 0.0 ? 0.5 : 0.05;
    if (texture2D(s_texColor, v_texcoord0).a * v_color0.a < threshold)
        discard;
    gl_FragColor = u_editorMask;
}
