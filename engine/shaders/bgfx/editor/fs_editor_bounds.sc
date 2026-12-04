$input v_color0, v_normal

#include <bgfx_shader.sh>

void main()
{
    gl_FragData[0] = vec4(0.0);
    gl_FragData[1] = v_color0;
}
