$input v_texcoord0, v_color0

#include "bgfx_shader.sh"
#include "noveltea_shader.sc"

SAMPLER2D(s_texColor, 0);
// x: Stage tone mapping curve (0 = ACES, 1 = Reinhard, 2 = None). yzw: reserved (0).
uniform vec4 u_hdrResolve;

vec3 noveltea_hdr_resolve_display(vec3 linear_rgb, float mode)
{
    return noveltea_linear_to_srgb(noveltea_stage_tone_map(linear_rgb, mode));
}

void main()
{
    vec4 scene = texture2D(s_texColor, v_texcoord0);
    float a = clamp(scene.a, 0.0, 1.0);
    vec3 S = max(scene.rgb, vec3_splat(0.0));
    vec3 C = a > 0.000001 ? (S / a) : vec3_splat(0.0);
    vec3 B = vec3_splat(0.0);
    float mode = u_hdrResolve.x;
    vec3 H = noveltea_hdr_resolve_display(B, mode);
    float h = max(H.r, max(H.g, H.b));
    float A = clamp(a + (1.0 - a) * h, 0.0, 1.0);
    vec3 rgb = clamp(a * noveltea_hdr_resolve_display(C + B, mode) + (1.0 - a) * H,
                     vec3_splat(0.0), vec3_splat(A));
    gl_FragColor = vec4(rgb, A);
}
