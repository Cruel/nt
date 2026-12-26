$input v_filterUv

#include "bgfx_shader.sh"
#include "noveltea_bloom.sc"

SAMPLER2D(s_texColor, 0);

// `v_filterUv` is an argument because HLSL and Metal varyings are local to main().
highp vec3 tap(highp vec2 uv, highp vec2 texels)
{
    return texture2DLod(s_texColor, uv + texels * u_bloom[0].xy, 0.0).rgb;
}

// Added to the next larger level by the blend state.
void main()
{
    highp vec3 sum = tap(v_filterUv, vec2(-1.0, 0.0)) + tap(v_filterUv, vec2(1.0, 0.0));
    sum += tap(v_filterUv, vec2(0.0, -1.0)) + tap(v_filterUv, vec2(0.0, 1.0));
    sum += (tap(v_filterUv, vec2(-0.5, -0.5)) + tap(v_filterUv, vec2(0.5, -0.5))) * 2.0;
    sum += (tap(v_filterUv, vec2(-0.5, 0.5)) + tap(v_filterUv, vec2(0.5, 0.5))) * 2.0;
    gl_FragColor = vec4(sum / 12.0 * u_bloom[1].z, 1.0);
}
