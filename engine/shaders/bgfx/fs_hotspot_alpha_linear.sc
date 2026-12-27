$input v_texcoord0, v_color0

#include "bgfx_shader.sh"
#define NOVELTEA_HOTSPOT_LINEAR
#include "noveltea_hotspot_alpha.sc"

void main()
{
    gl_FragColor = noveltea_hotspot_alpha(v_texcoord0, v_color0);
}
