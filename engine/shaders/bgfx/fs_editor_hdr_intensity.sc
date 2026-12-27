$input v_filterUv

#include "bgfx_shader.sh"
#include "noveltea_shader.sc"

SAMPLER2D(s_texColor, 0);

// Brightest channel of the premultiplied linear scene, as bloom reads it. Gray up to display
// white, then one color per doubling: blue, green, yellow, red, and magenta above 16.
void main()
{
    highp vec3 light = max(texture2DLod(s_texColor, v_filterUv, 0.0).rgb, vec3_splat(0.0));
    highp float brightness = max(light.r, max(light.g, light.b));
    vec3 color = noveltea_linear_to_srgb(vec3_splat(min(brightness, 1.0)));
    if (brightness > 16.0)
        color = vec3(1.0, 0.0, 1.0);
    else if (brightness > 8.0)
        color = vec3(1.0, 0.0, 0.0);
    else if (brightness > 4.0)
        color = vec3(1.0, 1.0, 0.0);
    else if (brightness > 2.0)
        color = vec3(0.0, 1.0, 0.0);
    else if (brightness > 1.001)
        color = vec3(0.0, 0.25, 1.0);
    gl_FragColor = vec4(color, 1.0);
}
