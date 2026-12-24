$input v_texcoord0, v_color0

#include "bgfx_shader.sh"
#include "noveltea_color_grade.sc"

SAMPLER2D(s_texColor, 0);
SAMPLER2D(s_videoAlpha, 1);

void main()
{
    vec4 texel = texture2D(s_texColor, v_texcoord0);
    if (u_colorGrade[5].w > 0.5)
        texel = noveltea_unpremultiply_alpha(texel);
    texel.a *= texture2D(s_videoAlpha, v_texcoord0).r;
    // Vertex alpha is output opacity, which follows the Color Matrix.
    gl_FragColor = noveltea_color_grade(vec4(texel.rgb * v_color0.rgb, texel.a)) * v_color0.a;
}
