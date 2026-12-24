$input a_position, a_normal, a_tangent, a_texcoord0, a_color0, a_indices, a_weight
$output v_texcoord0, v_color0, v_worldPos, v_worldNormal, v_worldTangent

#include "bgfx_shader.sh"
#include "noveltea_3d_lighting.sc"
#include "noveltea_mtoon_outline.sc"

void main()
{
    NtWorldVertex vertex = noveltea_3d_world_vertex(a_position, a_normal, a_tangent, a_indices, a_weight);
    gl_Position = noveltea_mtoon_outline_position(vertex, a_texcoord0);
    v_texcoord0 = a_texcoord0;
    v_color0 = a_color0;
    v_worldPos = vertex.position;
    v_worldNormal = vertex.normal;
    v_worldTangent = vertex.tangent;
}
