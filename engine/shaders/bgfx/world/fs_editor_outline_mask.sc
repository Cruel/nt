$input v_texcoord0, v_color0

#include "bgfx_shader.sh"

SAMPLER2D(s_texColor, 0);
uniform vec4 u_editorMask;

void main()
{
    // Inspection lines share the bounds attachment and bypass silhouette testing.
    if (u_editorMask.x < -1.5) {
        gl_FragData[0] = vec4(0.0);
        gl_FragData[1] = v_color0;
        return;
    }
    float threshold = u_editorMask.x < 0.0 ? 0.5 : 0.05;
    if (texture2D(s_texColor, v_texcoord0).a * v_color0.a < threshold)
        discard;
    gl_FragData[0] = u_editorMask;
    gl_FragData[1] = vec4(0.0);
}
