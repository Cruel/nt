#ifndef NOVELTEA_BLOOM_SC
#define NOVELTEA_BLOOM_SC

#include "noveltea_shader.sc"

// [0]: source texel size, source size in texels.
// [1]: threshold, threshold * softKnee, scatter, unused.
uniform highp vec4 u_bloom[2];

// Four levels can accumulate at scatter 1 without overflowing a half-float target.
#define NOVELTEA_BLOOM_LEVEL_MAX 16376.0

// Soft-knee highlight extraction from one premultiplied linear texel.
highp vec3 noveltea_bloom_extract(highp vec3 premultiplied_rgb)
{
    highp vec3 rgb = noveltea_half_rgb(premultiplied_rgb);
    highp float b = max(rgb.r, max(rgb.g, rgb.b));
    highp float t = u_bloom[1].x;
    highp float k = u_bloom[1].y;
    highp float q = clamp(b - t + k, 0.0, 2.0 * k);
    highp float knee = k > 0.000001 ? q * q / (4.0 * k) : 0.0;
    return rgb * (max(b - t, knee) / max(b, 0.000001));
}

#endif // NOVELTEA_BLOOM_SC
