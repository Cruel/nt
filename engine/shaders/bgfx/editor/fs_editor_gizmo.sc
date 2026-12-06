$input v_color0, v_normal

#include <bgfx_shader.sh>

void main()
{
    // Flat editor plane selectors and the view ring carry a zero normal.
    // Keep their semantic colors independent of camera lighting.
    float light = 1.0;
    if (dot(v_normal, v_normal) > 0.000001)
        light = 0.65 + 0.35 * abs(dot(normalize(v_normal), normalize(vec3(0.3, 0.5, 1.0))));
    gl_FragColor = vec4(v_color0.rgb * light, v_color0.a);
}
