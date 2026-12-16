$input v_texcoord0, v_color0

#include "bgfx_shader.sh"

uniform mat4 u_editorGridRotation;
uniform vec4 u_editorGridCamera;
uniform vec4 u_editorGridLens;

vec2 line_coverage(vec2 distance_to_line, vec2 footprint, float half_width)
{
    return 1.0 - smoothstep(vec2(max(half_width - 0.5, 0.0)), vec2(half_width + 0.5),
                            distance_to_line / footprint);
}

float grid_level(vec2 relative_position, vec2 footprint, float spacing, float half_width)
{
    // Keep the periodic phase relative to the eye at every subdivision scale.
    vec2 phase = relative_position / spacing + fract(u_editorGridCamera.xz / spacing);
    vec2 distance_to_line = abs(fract(phase + 0.5) - 0.5) * spacing;
    vec2 lines = line_coverage(distance_to_line, footprint, half_width);
    // Fade crowded subdivisions well before they become subpixel.
    lines *= smoothstep(vec2(10.0), vec2(24.0), spacing / footprint);
    return max(lines.x, lines.y);
}

void main()
{
    vec2 ndc = vec2(2.0 * v_texcoord0.x - 1.0, 1.0 - 2.0 * v_texcoord0.y);
    vec2 local = ndc * u_editorGridLens.xy;
    bool perspective = u_editorGridCamera.w > 0.5;
    vec3 origin = perspective ? vec3(0.0) :
        mul(u_editorGridRotation, vec4(local, 0.0, 0.0)).xyz;
    vec3 ray = mul(u_editorGridRotation, vec4(perspective ? local : vec2(0.0), -1.0, 0.0)).xyz;
    // Keep derivatives defined across the horizon. The grid is an editor
    // backdrop, independent of the authored scene's near/far clipping planes.
    float divisor = ray.y < 0.0 ? min(ray.y, -0.00001) : max(ray.y, 0.00001);
    float t = (-u_editorGridCamera.y - origin.y) / divisor;
    vec2 p = (origin + t * ray).xz;
    vec2 footprint = max(fwidth(p), vec2(0.000001));

    // Blend adjacent powers of ten. The next decade becomes a primary line
    // before it takes over as the secondary grid; no sudden subdivision pop.
    float level = clamp(log2(32.0 * max(footprint.x, footprint.y)) / log2(10.0), -3.0, 6.0);
    float spacing = pow(10.0, floor(level));
    float blend = smoothstep(0.0, 0.8, fract(level));
    float fine = grid_level(p, footprint, spacing, 0.5) * 0.14 * (1.0 - blend);
    float major = grid_level(p, footprint, spacing * 10.0, mix(0.8, 0.5, blend)) *
                  mix(0.38, 0.14, blend);
    float coarse = grid_level(p, footprint, spacing * 100.0, 0.8) * 0.38 * blend;
    float alpha = max(fine, max(major, coarse));
    vec4 color = vec4(vec3(0.48, 0.52, 0.58) * alpha, alpha);

    // World X and Z remain distinct from the adaptive grey subdivisions.
    vec2 axis = line_coverage(abs(p + u_editorGridCamera.xz), footprint, 1.0) * 0.85;
    color = mix(color, vec4(0.95, 0.24, 0.24, 1.0), axis.y);
    color = mix(color, vec4(0.22, 0.48, 1.0, 1.0), axis.x);

    float fade = smoothstep(0.005, 0.05, abs(ray.y) / length(ray));
    if (perspective && t <= 0.0) fade = 0.0;
    gl_FragColor = color * fade;
}
