#ifndef NOVELTEA_COLOR_GRADE_SC
#define NOVELTEA_COLOR_GRADE_SC

#include "noveltea_shader.sc"

// [0..3]: rows over straight RGBA. [4]: offsets.
// [5]: x enabled, y keep source alpha, z output opacity, w premultiplied source.
uniform vec4 u_colorGrade[6];

// Straight display-referred RGBA in, premultiplied RGBA out. Transparent input stays empty.
vec4 noveltea_color_grade(vec4 straight_rgba)
{
    if (straight_rgba.a <= 0.000001)
        return vec4_splat(0.0);
    vec4 graded = vec4(dot(u_colorGrade[0], straight_rgba), dot(u_colorGrade[1], straight_rgba),
                       dot(u_colorGrade[2], straight_rgba), dot(u_colorGrade[3], straight_rgba)) +
                  u_colorGrade[4];
    graded = clamp(graded, vec4_splat(0.0), vec4_splat(1.0));
    graded.a = mix(graded.a, straight_rgba.a, u_colorGrade[5].y);
    return noveltea_premultiply_alpha(graded);
}

#endif // NOVELTEA_COLOR_GRADE_SC
