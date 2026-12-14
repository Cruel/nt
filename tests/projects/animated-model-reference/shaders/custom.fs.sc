$input v_texcoord0, v_color0, v_worldPos, v_worldNormal, v_worldTangent

#include "bgfx_shader.sh"
#define NOVELTEA_3D_UNLIT
#include "world/noveltea_3d_lighting.sc"

void main()
{
    // Diagnostic basis encoding: signed normal Y, signed tangent X,
    // and amplified residual non-orthogonality. These are interpolated
    // vertex-stage values, rather than a second reconstruction of the basis.
    vec3 n = normalize(v_worldNormal);
    vec3 t = normalize(v_worldTangent.xyz);
    gl_FragColor = noveltea_3d_output(vec3(0.5 + 0.5 * n.y,
                                         0.5 + 0.5 * t.x,
                                         clamp(0.5 + 8.0 * dot(n, t), 0.0, 1.0)), 1.0);
}
