$input v_texcoord0, v_color0

#include "bgfx_shader.sh"
#include "noveltea_shader.sc"

SAMPLER2D(s_texColor, 0);
uniform vec4 u_ntModel[3];

void main()
{
    vec2 scaled = v_texcoord0 * u_ntModel[1].zw;
    vec2 cs = u_ntModel[2].xy;
    vec2 uv = u_ntModel[1].xy + vec2(cs.x * scaled.x - cs.y * scaled.y,
                                     cs.y * scaled.x + cs.x * scaled.y);
    vec4 color = texture2D(s_texColor, uv) * v_color0 * u_ntModel[0];
    if (u_ntModel[2].z == 1.0 && color.a < u_ntModel[2].w)
        discard;
    if (u_ntModel[2].z < 2.0)
        color.a = 1.0;
    // World surfaces store display-encoded premultiplied RGBA.
    vec3 linearRgb = clamp(color.rgb, vec3_splat(0.0), vec3_splat(1.0));
    color.rgb = mix(linearRgb * 12.92, 1.055 * pow(linearRgb, vec3_splat(1.0 / 2.4)) - 0.055,
                    step(vec3_splat(0.0031308), linearRgb));
    gl_FragColor = noveltea_premultiply_alpha(color);
}
