$input v_texcoord0, v_color0
#include <bgfx_shader.sh>
#include "noveltea_shader.sc"

SAMPLER2D(s_texColor, 0);
SAMPLER2D(s_field, 4);
uniform vec4 u_gain;

// Signed field height around mid-gray: red rises, blue falls.
void main()
{
    float height = texture2D(s_field, v_texcoord0).r * u_gain.x;
    vec3 shade = clamp(vec3(0.5 + height, 0.5, 0.5 - height), vec3_splat(0.0), vec3_splat(1.0));
    gl_FragColor = noveltea_premultiply_alpha(vec4(shade, 1.0) * texture2D(s_texColor, v_texcoord0) * v_color0);
}
