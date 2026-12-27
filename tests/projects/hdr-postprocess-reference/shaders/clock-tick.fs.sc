$input v_texcoord0
#include <bgfx_shader.sh>

SAMPLER2D(s_texColor, 0);
uniform vec4 u_seconds;
uniform vec4 u_row;
uniform vec4 u_frameWidth;
uniform vec4 u_frameHeight;
uniform vec4 u_tickColor;

// A 40x20 tick in authored pixels that crosses the frame once every eight seconds. It is mirrored
// at the top and bottom, because the vertical direction of the source UV depends on the backend.
void main()
{
    vec4 source = texture2D(s_texColor, v_texcoord0);
    vec2 pixel = v_texcoord0 * vec2(u_frameWidth.x, u_frameHeight.x);
    float row = min(pixel.y, u_frameHeight.x - pixel.y);
    float left = fract(u_seconds.x / 8.0) * u_frameWidth.x;
    float inside = step(left, pixel.x) * step(pixel.x, left + 40.0)
                 * step(u_row.x, row) * step(row, u_row.x + 20.0);
    gl_FragColor = mix(source, vec4(u_tickColor.rgb, 1.0), inside);
}
