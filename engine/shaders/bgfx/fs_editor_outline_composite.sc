$input v_texcoord0, v_color0

#include "bgfx_shader.sh"

SAMPLER2D(s_texColor, 0);
uniform vec4 u_editorOutline;

void main()
{
    vec2 uv = v_texcoord0;
    vec2 stepSize = u_editorOutline.xy;
    vec4 center = texture2D(s_texColor, uv);
    vec4 edges = max(texture2D(s_texColor, uv + vec2(stepSize.x, 0.0)),
                     texture2D(s_texColor, uv - vec2(stepSize.x, 0.0)));
    edges = max(edges, texture2D(s_texColor, uv + vec2(0.0, stepSize.y)));
    edges = max(edges, texture2D(s_texColor, uv - vec2(0.0, stepSize.y)));
    edges = max(edges, texture2D(s_texColor, uv + stepSize));
    edges = max(edges, texture2D(s_texColor, uv - stepSize));
    edges = max(edges, texture2D(s_texColor, uv + vec2(stepSize.x, -stepSize.y)));
    edges = max(edges, texture2D(s_texColor, uv + vec2(-stepSize.x, stepSize.y)));
    // The union of visible and hidden coverage defines the outer silhouette.
    // Each ownership hue retains both classifications even when meshes overlap.
    if (max(center.r, center.g) >= max(edges.r, edges.g)) edges.rg = vec2(0.0);
    if (max(center.b, center.a) >= max(edges.b, edges.a)) edges.ba = vec2(0.0);
    float cyan = max(edges.r, edges.g);
    float amber = max(edges.b, edges.a);
    bool readOnly = amber > cyan;
    float visible = readOnly ? edges.b : edges.r;
    float hidden = readOnly ? edges.a : edges.g;
    float strength = max(visible, hidden);
    if (strength == 0.0) discard;
    vec3 hue = readOnly ? vec3(1.0, 0.72, 0.2) : vec3(0.25, 0.8, 1.0);
    float alpha = strength;
    if (visible < strength)
    {
        float dash = mod(floor((gl_FragCoord.x + gl_FragCoord.y) / 5.0), 2.0);
        alpha *= mix(0.12, 0.48, dash);
    }
    gl_FragColor = vec4(hue * alpha, alpha);
}
