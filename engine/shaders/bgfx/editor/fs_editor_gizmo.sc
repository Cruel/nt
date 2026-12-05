$input v_color0, v_normal

#include <bgfx_shader.sh>

void main()
{
    float light = 0.65 + 0.35 * abs(dot(normalize(v_normal), normalize(vec3(0.3, 0.5, 1.0))));
    gl_FragColor = vec4(v_color0.rgb * light, v_color0.a);
}
