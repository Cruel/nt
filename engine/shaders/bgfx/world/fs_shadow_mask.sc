$input v_texcoord0, v_color0

#include "bgfx_shader.sh"

SAMPLER2D(s_baseColor, 0);
uniform vec4 u_uvTransform;
uniform vec4 u_uvRotation;
uniform vec4 u_baseColorFactor;
uniform vec4 u_alphaParams;

void main()
{
    vec2 p = v_texcoord0 * u_uvTransform.zw;
    vec2 cs = u_uvRotation.xy;
    vec2 uv = u_uvTransform.xy + vec2(cs.x * p.x - cs.y * p.y, cs.y * p.x + cs.x * p.y);
    float alpha = texture2D(s_baseColor, uv).a * v_color0.a * u_baseColorFactor.a;
    if (alpha < u_alphaParams.y)
        discard;
    gl_FragColor = vec4_splat(0.0);
}
