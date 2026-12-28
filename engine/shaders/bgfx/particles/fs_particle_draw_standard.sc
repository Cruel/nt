$input v_color0, v_texcoord0, v_particle, v_worldPos

#include "bgfx_shader.sh"
#include "nt_particle_draw.sh"

SAMPLER2D(s_texColor, 0);

uniform vec4 u_softness;
uniform vec4 u_emission;

void main()
{
    // The slot is sRGB, so the sampler already returns linear light.
    vec4 color = texture2D(s_texColor, v_texcoord0.xy) * v_color0;
    float softness = clamp(u_softness.x, 0.0, 1.0);
    if (softness > 0.0)
        color.a *= 1.0 - smoothstep(1.0 - softness, 1.0, length(v_texcoord0.zw * 2.0 - 1.0));
    if (noveltea_output_is_linear_hdr(u_outputPipeline))
        color.rgb *= max(u_emission.x, 0.0);
    gl_FragColor = nt_particle_output(color, v_texcoord0.zw, v_worldPos);
}
