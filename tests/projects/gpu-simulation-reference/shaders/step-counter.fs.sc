$input v_texcoord0
#include <bgfx_shader.sh>

SAMPLER2D(s_prevState0, 0);

void main()
{
    gl_FragData[0] = vec4(texture2D(s_prevState0, v_texcoord0).r + 1.0, 0.0, 0.0, 1.0);
}
