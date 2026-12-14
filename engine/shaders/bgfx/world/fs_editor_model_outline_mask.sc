$input v_texcoord0, v_color0

#include "bgfx_shader.sh"

SAMPLER2D(s_texColor, 0);
uniform vec4 u_ntModel[3];
uniform vec4 u_editorMask;

void main()
{
    vec2 scaled = v_texcoord0 * u_ntModel[1].zw;
    vec2 cs = u_ntModel[2].xy;
    vec2 uv = u_ntModel[1].xy + vec2(cs.x * scaled.x - cs.y * scaled.y,
                                     cs.y * scaled.x + cs.x * scaled.y);
    float alpha = texture2D(s_texColor, uv).a * v_color0.a * u_ntModel[0].a;
    float mode = u_ntModel[2].z;
    if ((mode == 1.0 && alpha < u_ntModel[2].w) ||
        (mode == 2.0 && alpha < (u_editorMask.x < 0.0 ? 0.5 : 0.05)))
        discard;
    gl_FragData[0] = u_editorMask;
    gl_FragData[1] = vec4(0.0);
}
