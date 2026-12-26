$input v_texcoord0, v_color0

#include "bgfx_shader.sh"
#include "noveltea_hdr_resolve.sc"

SAMPLER2D(s_texColor, 0);
// x: Stage tone mapping curve (0 = ACES, 1 = Reinhard, 2 = None). yzw: used by bloom_resolve.
uniform vec4 u_hdrResolve;

void main()
{
    gl_FragColor = noveltea_hdr_resolve(texture2D(s_texColor, v_texcoord0), vec3_splat(0.0),
                                        u_hdrResolve.x);
}
