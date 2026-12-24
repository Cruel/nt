$input v_texcoord0, v_color0

#include "noveltea_masked_quad.sc"

void main()
{
    gl_FragColor = noveltea_masked_quad(v_texcoord0, v_color0, vec3_splat(0.0));
}
