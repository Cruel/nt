SAMPLER2D(s_prevState0, 0);
uniform vec4 u_simDeltaTime;
uniform vec4 u_simResolution;
uniform vec4 u_impulsePos[8];
uniform vec4 u_impulseDir[8];
uniform vec4 u_impulseCount;

float simulationImpulse(vec2 uv)
{
    float accumulated = 0.0;
    for (int i = 0; i < int(clamp(u_impulseCount.x, 0.0, 8.0)); ++i)
    {
        vec2 offset = (uv - u_impulsePos[i].xy) * u_simResolution.xy;
        float radius = max(u_impulsePos[i].z * min(u_simResolution.x, u_simResolution.y), 1.0);
        accumulated += u_impulsePos[i].w * max(1.0 - length(offset) / radius, 0.0);
    }
    return accumulated;
}
