$input v_filterUv

#include "bgfx_shader.sh"
#include "noveltea_bloom.sc"

SAMPLER2D(s_texColor, 0);

highp vec3 extract_texel(highp vec2 texel)
{
    highp vec2 inside = clamp(texel, vec2_splat(0.0), u_bloom[0].zw - vec2_splat(1.0));
    return noveltea_bloom_extract(
        texture2DLod(s_texColor, (inside + vec2_splat(0.5)) * u_bloom[0].xy, 0.0).rgb);
}

// Bilinear filtering by hand: hardware would average texels before the extraction.
highp vec3 extract_bilinear(highp vec2 texels)
{
    highp vec2 position = texels - vec2_splat(0.5);
    highp vec2 base = floor(position);
    highp vec2 blend = position - base;
    return mix(mix(extract_texel(base), extract_texel(base + vec2(1.0, 0.0)), blend.x),
               mix(extract_texel(base + vec2(0.0, 1.0)), extract_texel(base + vec2(1.0, 1.0)),
                   blend.x),
               blend.y);
}

void main()
{
    highp vec2 center = v_filterUv * u_bloom[0].zw;
    highp vec3 sum = extract_bilinear(center) * 4.0;
    sum += extract_bilinear(center + vec2(-1.0, -1.0));
    sum += extract_bilinear(center + vec2(1.0, -1.0));
    sum += extract_bilinear(center + vec2(-1.0, 1.0));
    sum += extract_bilinear(center + vec2(1.0, 1.0));
    gl_FragColor = vec4(min(sum / 8.0, vec3_splat(NOVELTEA_BLOOM_LEVEL_MAX)), 1.0);
}
