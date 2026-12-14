$input v_texcoord0, v_color0, v_worldPos, v_worldNormal, v_worldTangent

#include "bgfx_shader.sh"
#define NOVELTEA_3D_UNLIT
#include "world/noveltea_3d_lighting.sc"

SAMPLER2D(s_baseColor, 0);
uniform vec4 u_baseColorFactor;
uniform vec4 u_strength;

void main()
{
    vec4 base = texture2D(s_baseColor, noveltea_3d_uv(v_texcoord0)) * v_color0 * u_baseColorFactor;
    gl_FragColor = noveltea_3d_output(base.rgb * vec3(u_strength.x, 1.0, 0.5), base.a);
}
