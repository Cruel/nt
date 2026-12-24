#ifndef NOVELTEA_DEFORMATION_SC
#define NOVELTEA_DEFORMATION_SC

// [0]: texcoord to artwork UV, scale xy and offset zw. [1]: xyz displacement at full strength.
// [2]: lever row over (u, v, 1). [3]: influence channel selector.
uniform highp vec4 u_deform[4];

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
    highp float lever = dot(u_deform[2].xyz, vec3(uv, 1.0));
    highp float strength = lever * lever;
#ifdef NOVELTEA_DEFORM_WEIGHTS
    strength *= dot(texture2DLod(s_deformWeights, uv, 0.0), u_deform[3]);
#endif
    return u_deform[1].xyz * strength;
}

vec2 noveltea_deformation(vec2 texcoord)
{
    return noveltea_displacement(noveltea_artwork_uv(texcoord)).xy;
}

#endif // NOVELTEA_DEFORMATION_SC
