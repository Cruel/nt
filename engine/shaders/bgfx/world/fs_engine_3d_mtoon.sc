$input v_texcoord0, v_color0, v_worldPos, v_worldNormal, v_worldTangent

#include "bgfx_shader.sh"
#define NOVELTEA_MTOON_LIGHTING 1
#include "noveltea_3d_lighting.sc"
#include "noveltea_mtoon.sc"
