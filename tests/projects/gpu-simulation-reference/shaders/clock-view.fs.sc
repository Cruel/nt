$input v_texcoord0, v_color0
#include <bgfx_shader.sh>
#include "noveltea_shader.sc"

SAMPLER2D(s_texColor, 0);
SAMPLER2D(s_field, 4);
uniform vec4 u_steps;

// Fills one part of `u_steps` for every step the field has taken since it was reset.
void main()
{
    float steps = texture2DLod(s_field, vec2(0.5, 0.5), 0.0).r;
    float lit = step(v_texcoord0.x * u_steps.x, steps);
    gl_FragColor = noveltea_premultiply_alpha(vec4(vec3_splat(lit), 1.0) * texture2D(s_texColor, v_texcoord0) * v_color0);
}
