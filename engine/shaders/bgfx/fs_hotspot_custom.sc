$input v_texcoord0, v_color0

#include "bgfx_shader.sh"
#include "noveltea_hotspot_custom.sc"

void main()
{
    gl_FragColor = noveltea_hotspot_custom(v_texcoord0, v_color0);
}
