#ifndef NOVELTEA_HOTSPOT_CUSTOM_SC
#define NOVELTEA_HOTSPOT_CUSTOM_SC

#include "noveltea_shader.sc"

SAMPLER2D(s_hotspotImage, 0);
SAMPLER2D(s_hotspotMask, 1);
uniform vec4 u_time;
uniform vec4 u_hotspotBounds;
uniform vec4 u_hotspotHovered;
uniform vec4 u_hotspotPressed;
uniform vec4 u_hotspotImageDimensions;
uniform vec4 u_hotspotMaskDimensions;

float hotspotCoverage(vec2 uv)
{
    vec2 lower = u_hotspotBounds.xy;
    vec2 upper = lower + u_hotspotBounds.zw;
    float inside = step(lower.x, uv.x) * step(lower.y, uv.y) * step(uv.x, upper.x) *
                   step(uv.y, upper.y);
    return texture2D(s_hotspotMask, uv).r * texture2D(s_hotspotImage, uv).a * inside;
}

// Premultiplied highlight over straight `tint`. NOVELTEA_HOTSPOT_LINEAR writes linear light.
vec4 noveltea_hotspot_custom(vec2 uv, vec4 tint)
{
    vec2 texel = 1.0 / max(u_hotspotMaskDimensions.xy, vec2(1.0));
    float coverage = hotspotCoverage(uv);
    float neighbor = min(
        min(hotspotCoverage(uv + vec2(texel.x, 0.0)),
            hotspotCoverage(uv - vec2(texel.x, 0.0))),
        min(hotspotCoverage(uv + vec2(0.0, texel.y)),
            hotspotCoverage(uv - vec2(0.0, texel.y))));
    float border = clamp(coverage - neighbor, 0.0, 1.0);
    float interaction = max(u_hotspotHovered.x, u_hotspotPressed.x);
    float sweep = 0.5 + 0.5 * sin((uv.x + uv.y) * 18.0 - u_time.x * 3.5);
    float intensity = mix(0.24, 0.44, u_hotspotPressed.x) + border * 0.46 + sweep * 0.12;
    float alpha = coverage * interaction * intensity;
    vec3 color = mix(vec3(0.08, 0.58, 0.92), vec3(0.48, 0.94, 1.0),
                     clamp(border + sweep * 0.35, 0.0, 1.0));
#ifdef NOVELTEA_HOTSPOT_LINEAR
    vec3 rgb = noveltea_srgb_to_linear(color) * noveltea_srgb_to_linear(tint.rgb);
#else
    vec3 rgb = color * tint.rgb;
#endif
    return noveltea_premultiply_alpha(vec4(rgb, alpha * tint.a));
}

#endif // NOVELTEA_HOTSPOT_CUSTOM_SC
