$input v_texcoord0, v_color0

#include "bgfx_shader.sh"

// Minimal raw-data simulation: signed, unbounded replacement writes to every attachment.
SAMPLER2D(s_state0, 0);
SAMPLER2D(s_state1, 1);
SAMPLER2D(s_state2, 2);
SAMPLER2D(s_state3, 3);
SAMPLER2D(s_upstream, 4);
// Added to state0 each step.
uniform highp vec4 u_delta;

void main()
{
    highp vec4 state0 = texture2DLod(s_state0, v_texcoord0, 0.0);
    highp vec4 state1 = texture2DLod(s_state1, v_texcoord0, 0.0);
    // Row and column gradients expose any flip between substeps.
    gl_FragData[0] = state0 + u_delta * vec4(1.0, floor(v_texcoord0.x * 4.0),
                                             floor(v_texcoord0.y * 4.0), 1.0);
    // Order-sensitive accumulation: state1 sees the previous substep of state0.
    gl_FragData[1] = state1 * 0.5 + state0;
    gl_FragData[2] = texture2DLod(s_state2, v_texcoord0, 0.0) - u_delta;
    gl_FragData[3] = texture2DLod(s_state3, v_texcoord0, 0.0) +
                     texture2DLod(s_upstream, v_texcoord0, 0.0);
}
