#ifndef NOVELTEA_ACTIVE_TEXT_STYLE_SC
#define NOVELTEA_ACTIVE_TEXT_STYLE_SC

#include "noveltea_shader.sc"

uniform vec4 u_textStyleOutline;
uniform vec4 u_textStyleShadow;
uniform vec4 u_textStyleGlow;
uniform vec4 u_textStyleParams;
uniform vec4 u_outputPipeline;

vec4 noveltea_active_text_style(float atlas_value, float sdf_range, float sample_width, vec4 fill)
{
    if (noveltea_output_is_linear_hdr(u_outputPipeline))
    {
        vec4 linear_fill = vec4(noveltea_srgb_to_linear(fill.rgb), fill.a);
        vec4 linear_outline = vec4(noveltea_srgb_to_linear(u_textStyleOutline.rgb), u_textStyleOutline.a);
        vec4 linear_shadow = vec4(noveltea_srgb_to_linear(u_textStyleShadow.rgb), u_textStyleShadow.a);
        vec4 linear_glow = vec4(noveltea_srgb_to_linear(u_textStyleGlow.rgb), u_textStyleGlow.a);
        return noveltea_text_style(atlas_value, sdf_range, sample_width, linear_fill,
            linear_outline, linear_shadow, linear_glow, u_textStyleParams);
    }
    return noveltea_text_style(atlas_value, sdf_range, sample_width, fill,
        u_textStyleOutline, u_textStyleShadow, u_textStyleGlow, u_textStyleParams);
}

#endif
