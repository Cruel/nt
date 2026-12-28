$input v_texcoord0

#include "bgfx_shader.sh"

SAMPLER2D(s_texColor, 0);
SAMPLER2D(s_texState1, 1);
uniform vec4 u_simulationInspection;

vec4 sample_uv(vec2 uv)
{
    return vec4(uv.x, mix(uv.y, 1.0 - uv.y, u_simulationInspection.y), 0.0, 0.0);
}

vec4 field_at(vec2 uv)
{
    return texture2D(s_texColor, sample_uv(uv).xy);
}

void main()
{
    if (u_simulationInspection.x > 1.5)
    {
        // Particle velocity / age split view: left half signed velocity RGB, right half age heatmap.
        bool age_panel = v_texcoord0.x >= 0.5;
        vec2 uv = sample_uv(vec2(fract(v_texcoord0.x * 2.0), v_texcoord0.y)).xy;
        vec4 state0 = texture2D(s_texColor, uv);
        vec4 state1 = texture2D(s_texState1, uv);
        float age_unit = u_simulationInspection.z > 0.0 ? u_simulationInspection.z : 1.0;
        float age = state0.w * age_unit;
        float lifetime = state1.w;
        if (lifetime <= 0.0 || age >= lifetime)
        {
            gl_FragColor = vec4(0.05, 0.05, 0.07, 1.0);
        }
        else if (age_panel)
        {
            float t = clamp(age / max(lifetime, 0.000001), 0.0, 1.0);
            vec3 young = vec3(0.1, 0.85, 0.9);
            vec3 mid = vec3(0.95, 0.85, 0.15);
            vec3 old = vec3(0.95, 0.2, 0.15);
            vec3 ramp = t < 0.5 ? mix(young, mid, t * 2.0) : mix(mid, old, (t - 0.5) * 2.0);
            gl_FragColor = vec4(ramp, 1.0);
        }
        else
        {
            vec3 vel = state1.xyz;
            vec3 compressed = vel / (vec3_splat(1.0) + abs(vel));
            gl_FragColor = vec4(vec3_splat(0.5) + 0.5 * compressed, 1.0);
        }
    }
    else if (u_simulationInspection.x > 0.5)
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
