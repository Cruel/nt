$input v_filterUv

#include "bgfx_shader.sh"
#include "noveltea_bloom.sc"

SAMPLER2D(s_texColor, 0);

// `v_filterUv` is an argument because HLSL and Metal varyings are local to main().
highp vec3 tap(highp vec2 uv, highp vec2 texels)
{
    return texture2DLod(s_texColor, uv + texels * u_bloom[0].xy, 0.0).rgb;
}

void main()
{
    highp vec3 sum = tap(v_filterUv, vec2(0.0, 0.0)) * 4.0;
    sum += tap(v_filterUv, vec2(-1.0, -1.0)) + tap(v_filterUv, vec2(1.0, -1.0));
    sum += tap(v_filterUv, vec2(-1.0, 1.0)) + tap(v_filterUv, vec2(1.0, 1.0));
    gl_FragColor = vec4(min(sum / 8.0, vec3_splat(NOVELTEA_BLOOM_LEVEL_MAX)), 1.0);
}
