$input v_texcoord0
#include <bgfx_shader.sh>

SAMPLER2D(s_texColor, 0);
uniform vec4 u_amount;

void main()
{
    vec4 source = texture2D(s_texColor, v_texcoord0);
    gl_FragColor = vec4(mix(source.rgb, source.brg, clamp(u_amount.x, 0.0, 1.0)), source.a);
}
