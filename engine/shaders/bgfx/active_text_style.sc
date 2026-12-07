#ifndef NOVELTEA_ACTIVE_TEXT_STYLE_SC
#define NOVELTEA_ACTIVE_TEXT_STYLE_SC

#include "noveltea_shader.sc"

uniform vec4 u_textStyleOutline;
uniform vec4 u_textStyleShadow;
uniform vec4 u_textStyleGlow;
uniform vec4 u_textStyleParams;

vec4 noveltea_active_text_style(float atlas_value, float sdf_range, float sample_width, vec4 fill)
{
    return noveltea_text_style(atlas_value, sdf_range, sample_width, fill,
        u_textStyleOutline, u_textStyleShadow, u_textStyleGlow, u_textStyleParams);
}

#endif
