$input v_texcoord0, v_color0

#include "bgfx_shader.sh"

SAMPLER2D(s_texColor, 0);
SAMPLER2D(s_editorBounds, 1);
uniform vec4 u_editorOutline;
uniform vec4 u_editorOutlineColors[2];

vec4 neighbors(vec2 uv, vec2 stepSize)
{
    vec4 edges = max(texture2D(s_texColor, uv + vec2(stepSize.x, 0.0)),
                     texture2D(s_texColor, uv - vec2(stepSize.x, 0.0)));
    edges = max(edges, texture2D(s_texColor, uv + vec2(0.0, stepSize.y)));
    edges = max(edges, texture2D(s_texColor, uv - vec2(0.0, stepSize.y)));
    edges = max(edges, texture2D(s_texColor, uv + stepSize));
    edges = max(edges, texture2D(s_texColor, uv - stepSize));
    edges = max(edges, texture2D(s_texColor, uv + vec2(stepSize.x, -stepSize.y)));
    edges = max(edges, texture2D(s_texColor, uv + vec2(-stepSize.x, stepSize.y)));
    return edges;
}

vec4 outerEdge(vec4 center, vec4 edges)
{
    // The union of visible and hidden coverage defines the outer silhouette.
    // Each ownership hue retains both classifications even when meshes overlap.
    if (max(center.r, center.g) >= max(edges.r, edges.g)) edges.rg = vec2(0.0);
    if (max(center.b, center.a) >= max(edges.b, edges.a)) edges.ba = vec2(0.0);
    return edges;
}

void main()
{
    vec2 uv = v_texcoord0;
    vec2 stepSize = u_editorOutline.xy;
    vec4 center = texture2D(s_texColor, uv);
    vec4 edges = outerEdge(center, neighbors(uv, stepSize));
    float editable = max(edges.r, edges.g);
    float locked = max(edges.b, edges.a);
    bool readOnly = locked > editable;
    float visible = readOnly ? edges.b : edges.r;
    float hidden = readOnly ? edges.a : edges.g;
    float strength = max(visible, hidden);
    vec3 hue = readOnly ? u_editorOutlineColors[1].rgb : u_editorOutlineColors[0].rgb;
    float alpha = strength;
    if (visible < strength)
    {
        float dash = mod(floor((gl_FragCoord.x + gl_FragCoord.y) / 5.0), 2.0);
        alpha *= mix(0.12, 0.48, dash);
    }
    if (strength == 0.0)
    {
        // The secondary attachment holds depth-classified oriented bounds.
        vec4 bounds = texture2D(s_editorBounds, uv);
        float shown = max(bounds.r, bounds.b);
        float hiddenBounds = max(bounds.g, bounds.a) * u_editorOutlineColors[1].a;
        if (max(shown, hiddenBounds) > 0.0)
        {
            readOnly = shown > 0.0 ? bounds.b > bounds.r : bounds.a > bounds.g;
            hue = readOnly ? u_editorOutlineColors[1].rgb : u_editorOutlineColors[0].rgb;
            float dash = mod(floor((gl_FragCoord.x + gl_FragCoord.y) / 5.0), 2.0);
            alpha = u_editorOutlineColors[0].a *
                (shown > 0.0 ? shown : hiddenBounds * mix(0.12, 0.48, dash));
        }
        else
        {
            vec4 border = outerEdge(center, neighbors(uv, stepSize + u_editorOutline.zw));
            alpha = max(border.r, border.b) * 0.85;
            hue = vec3(0.025, 0.025, 0.025);
        }
    }
    if (alpha == 0.0) discard;
    gl_FragColor = vec4(hue * alpha, alpha);
}
