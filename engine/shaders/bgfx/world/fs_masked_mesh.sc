$input v_texcoord0, v_color0, v_worldPos

#include "noveltea_masked_quad.sc"

void main()
{
    gl_FragColor = noveltea_masked_quad(v_texcoord0, v_color0, v_worldPos);
}
