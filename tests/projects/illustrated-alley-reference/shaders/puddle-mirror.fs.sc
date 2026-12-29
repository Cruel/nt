$input v_texcoord0, v_color0
#include <bgfx_shader.sh>
#include "noveltea_shader.sc"

SAMPLER2D(s_texColor, 0);
SAMPLER2D(s_field, 4);
SAMPLER2D(s_reflection, 5);
SAMPLER2D(s_shore, 6);
uniform vec4 u_ripple;
uniform vec4 u_glow;
uniform vec4 u_wetness;
uniform vec4 u_outputPipeline;

// Mirrors painted artwork, bent by the slope of the water field.
void main()
{
    vec2 slope = texture2D(s_field, v_texcoord0).ba * u_ripple.x;
    vec2 uv = clamp(v_texcoord0 + slope, vec2_splat(0.004), vec2_splat(0.996));
    vec3 mirrored = noveltea_srgb_to_linear(texture2D(s_reflection, uv).rgb);
    // Only the painted lights grow beyond the artwork, so bloom leaves the dark water alone.
    float light = smoothstep(0.12, 0.5, max(mirrored.r, max(mirrored.g, mirrored.b)));
    mirrored *= 1.0 + light * u_glow.x;
    mirrored += vec3(0.55, 0.65, 0.8) * clamp((slope.x + slope.y) * 2.0, 0.0, 0.15);
    vec4 tint = texture2D(s_texColor, v_texcoord0) * v_color0;
    float water = texture2D(s_shore, v_texcoord0).r * clamp(u_wetness.x, 0.0, 1.0);
    gl_FragColor = noveltea_output_from_linear(
        vec4(mirrored * noveltea_srgb_to_linear(tint.rgb), water * tint.a), u_outputPipeline);
}
