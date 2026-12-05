$input v_texcoord0, v_color0

#include "bgfx_shader.sh"

uniform mat4 u_editorGridRotation;
uniform vec4 u_editorGridCamera;
uniform vec4 u_editorGridLens;

void main()
{
    vec2 ndc = vec2(2.0 * v_texcoord0.x - 1.0, 1.0 - 2.0 * v_texcoord0.y);
    vec2 local = ndc * u_editorGridLens.xy;
    bool perspective = u_editorGridCamera.w > 0.5;
    vec3 origin = perspective ? vec3(0.0) :
        mul(u_editorGridRotation, vec4(local, 0.0, 0.0)).xyz;
    vec3 ray = mul(u_editorGridRotation, vec4(perspective ? local : vec2(0.0), -1.0, 0.0)).xyz;
    if (abs(ray.y) < 0.00001) discard;
    float t = (-u_editorGridCamera.y - origin.y) / ray.y;
    if (t < u_editorGridLens.z || t > u_editorGridLens.w) discard;
    vec3 p = origin + t * ray;
    float fade = 1.0 - smoothstep(12.0, 80.0, length(p));
    if (fade <= 0.0) discard;
    // Keep periodic coordinates relative to the camera even at large origins.
    vec2 xz = p.xz + fract(u_editorGridCamera.xz);
    vec2 width = max(fwidth(xz), vec2(0.0001));
    vec2 lines = 1.0 - smoothstep(vec2(0.0), width, abs(fract(xz + 0.5) - 0.5));
    vec2 axis = 1.0 - smoothstep(vec2(0.0), width * 1.5,
                                 abs(p.xz + u_editorGridCamera.xz));
    vec3 hue = mix(vec3(0.48, 0.52, 0.58), vec3(0.95, 0.24, 0.24), axis.y);
    hue = mix(hue, vec3(0.22, 0.48, 1.0), axis.x);
    float alpha = fade * max(max(lines.x, lines.y) * 0.32, max(axis.x, axis.y) * 0.85);
    gl_FragColor = vec4(hue * alpha, alpha);
}
