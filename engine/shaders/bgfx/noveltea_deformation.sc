#ifndef NOVELTEA_DEFORMATION_SC
#define NOVELTEA_DEFORMATION_SC

// [0]: texcoord to artwork UV, scale xy and offset zw. [1].w selects the behavior: 0 sway, 1 weighted
// transform, 2 bend, 3 wave, 4 displacement map, 5 interactive ripple.
// Sway [1]: xyz displacement at full strength. [2]: lever row over (u, v, 1). [3]: influence
// channel selector.
// Weighted transform: [1] and [2]: xyz of the whole artwork's right and down edges. [3]: slots in
// use. [4..6] and [7..9]: right and down displacement of the RGBA slots over u, v and 1.
// The others: [1], [2] and [6]: xyz axes. [4] and [5]: rows over (u, v, 1), see CurveSample. [3]:
// influence channel selector. [4].w: bend angle or ripple 1/radius. [5].w: bend falloff or ripple
// 2*pi/wavelength. [2].w: 1 when a map's alpha scales its movement, or ripple phase in radians.
uniform highp vec4 u_deform[10];

#ifdef NOVELTEA_DEFORM_WEIGHTS
SAMPLER2D(s_deformWeights, 15);
#endif

highp vec2 noveltea_artwork_uv(highp vec2 texcoord)
{
    // Blur padding extends beyond the artwork. Extend its edge displacement into the halo.
    return clamp(texcoord * u_deform[0].xy + u_deform[0].zw, vec2_splat(0.0), vec2_splat(1.0));
}

// The only displaced-position evaluator: every space and pass goes through it.
highp vec3 noveltea_displacement(highp vec2 uv)
{
    highp float behavior = u_deform[1].w;
    highp vec3 place = vec3(uv, 1.0);
#ifdef NOVELTEA_DEFORM_WEIGHTS
    if (behavior > 3.5 && behavior < 4.5)
    {
        highp vec4 map = texture2DLod(
            s_deformWeights, vec2(dot(u_deform[4].xyz, place), dot(u_deform[5].xyz, place)), 0.0);
        // Decode first: amplitude and alpha scale the signed value, never the stored one.
        highp vec3 moved = map.xyz * 2.0 - vec3_splat(1.0);
        return (u_deform[1].xyz * moved.x + u_deform[2].xyz * moved.y + u_deform[6].xyz * moved.z)
             * (u_deform[2].w > 0.5 ? map.w : 1.0);
    }
    highp vec4 weights = texture2DLod(s_deformWeights, uv, 0.0) * u_deform[3];
#else
    highp vec4 weights = u_deform[3];
#endif
    highp float total = dot(weights, vec4_splat(1.0));
    if (behavior > 4.5)
    {
        highp vec2 delta = vec2(dot(u_deform[4].xyz, place), dot(u_deform[5].xyz, place));
        highp float dist = length(delta);
        highp float t = clamp(1.0 - dist * u_deform[4].w, 0.0, 1.0);
        highp float env = t * t * (3.0 - 2.0 * t);
        highp float w = sin(dist * u_deform[5].w + u_deform[2].w) * env * total;
        highp vec2 radial = dist > 1e-5 ? delta / dist : vec2(0.0, 0.0);
        return (u_deform[1].xyz * radial.x + u_deform[2].xyz * radial.y + u_deform[6].xyz) * w;
    }
    if (behavior > 2.5)
        return u_deform[1].xyz * (sin(dot(u_deform[4].xyz, place)) * total);
    if (behavior > 1.5)
    {
        highp float along = dot(u_deform[4].xyz, place);
        highp float across = dot(u_deform[5].xyz, place);
        // pow() is undefined for a negative base, and both sides curve the same way.
        highp float angle = u_deform[4].w * pow(abs(along), u_deform[5].w) * sign(along);
        highp float s = sin(angle);
        // 1 - cos(angle) without losing small angles.
        highp float c = 2.0 * sin(angle * 0.5) * sin(angle * 0.5);
        return (u_deform[1].xyz * (-along * c - across * s)
              + u_deform[2].xyz * (along * s - across * c)) * total;
    }
    if (behavior > 0.5)
    {
        // Every slot moves the same rest point. Weight left below one stays at rest.
        weights /= max(total, 1.0);
        return u_deform[1].xyz * dot(weights, u_deform[4] * uv.x + u_deform[5] * uv.y + u_deform[6])
             + u_deform[2].xyz * dot(weights, u_deform[7] * uv.x + u_deform[8] * uv.y + u_deform[9]);
    }
    highp float lever = dot(u_deform[2].xyz, place);
    return u_deform[1].xyz * (lever * lever * total);
}

vec2 noveltea_deformation(vec2 texcoord)
{
    return noveltea_displacement(noveltea_artwork_uv(texcoord)).xy;
}

#endif // NOVELTEA_DEFORMATION_SC
