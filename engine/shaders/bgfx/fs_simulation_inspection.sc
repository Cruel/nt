$input v_texcoord0

#include "bgfx_shader.sh"

SAMPLER2D(s_texColor, 0);
uniform vec4 u_simulationInspection;

vec4 field_at(vec2 uv)
{
    uv.y = mix(uv.y, 1.0 - uv.y, u_simulationInspection.y);
    return texture2D(s_texColor, uv);
}

void main()
{
    if (u_simulationInspection.x > 0.5)
    {
        // One full field per RGBA channel; mid-gray is zero.
        vec2 cell = step(vec2(0.5), v_texcoord0);
        vec4 field = field_at(fract(v_texcoord0 * 2.0));
        float value = mix(mix(field.r, field.g, cell.x),
                          mix(field.b, field.a, cell.x), cell.y);
        float gray = 0.5 + 0.5 * sign(value) * (1.0 - 1.0 / (1.0 + abs(value)));
        gl_FragColor = vec4_splat(gray);
        gl_FragColor.a = 1.0;
    }
    else
    {
        vec3 field = field_at(v_texcoord0).rgb;
        vec3 positive = max(field, vec3(0.0));
        float negative = max(-field.r, 0.0);
        gl_FragColor = vec4(vec3(1.0) - vec3(1.0) / (vec3(1.0) + positive) +
                            vec3(0.0, 0.0, 1.0 - 1.0 / (1.0 + negative)), 1.0);
    }
}
