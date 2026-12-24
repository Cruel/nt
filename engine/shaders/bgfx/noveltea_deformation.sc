#ifndef NOVELTEA_DEFORMATION_SC
#define NOVELTEA_DEFORMATION_SC

// [0]: texcoord to artwork UV, scale xy and offset zw. [1].w: 1 for a weighted transform.
// Otherwise [1]: xyz displacement at full strength. [2]: lever row over (u, v, 1). [3]: influence
// channel selector.
// Weighted transform: [1] and [2]: xyz of the whole artwork's right and down edges. [3]: slots in
// use. [4..6] and [7..9]: right and down displacement of the RGBA slots over u, v and 1.
uniform highp vec4 u_deform[10];

#ifdef NOVELTEA_DEFORM_WEIGHTS
SAMPLER2D(s_deformWeights, 15);
#endif

highp vec2 noveltea_artwork_uv(highp vec2 texcoord)
{
    return texcoord * u_deform[0].xy + u_deform[0].zw;
}

// The only displaced-position evaluator: every space and pass goes through it.
highp vec3 noveltea_displacement(highp vec2 uv)
{
#ifdef NOVELTEA_DEFORM_WEIGHTS
    highp vec4 weights = texture2DLod(s_deformWeights, uv, 0.0) * u_deform[3];
    highp float total = dot(weights, vec4_splat(1.0));
    if (u_deform[1].w > 0.5)
    {
        // Every slot moves the same rest point. Weight left below one stays at rest.
        weights /= max(total, 1.0);
        return u_deform[1].xyz * dot(weights, u_deform[4] * uv.x + u_deform[5] * uv.y + u_deform[6])
             + u_deform[2].xyz * dot(weights, u_deform[7] * uv.x + u_deform[8] * uv.y + u_deform[9]);
    }
#endif
    highp float lever = dot(u_deform[2].xyz, vec3(uv, 1.0));
    highp float strength = lever * lever;
#ifdef NOVELTEA_DEFORM_WEIGHTS
    strength *= total;
#endif
    return u_deform[1].xyz * strength;
}

vec2 noveltea_deformation(vec2 texcoord)
{
    return noveltea_displacement(noveltea_artwork_uv(texcoord)).xy;
}

#endif // NOVELTEA_DEFORMATION_SC
