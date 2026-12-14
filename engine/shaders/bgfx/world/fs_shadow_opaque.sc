$input v_texcoord0, v_color0

#include "bgfx_shader.sh"

void main()
{
    // The producer disables color writes; only fixed-function depth is stored.
    gl_FragColor = vec4_splat(0.0);
}
