$input v_filterUv

#include "bgfx_shader.sh"
#include "noveltea_bloom.sc"
#include "noveltea_hdr_resolve.sc"

SAMPLER2D(s_texColor, 0);
SAMPLER2D(s_bloom, 1);
// x: Stage tone mapping curve. y: bloom intensity. z: 0 = picture, 1 = extraction, 2 = bloom.
uniform highp vec4 u_hdrResolve;

void main()
{
    highp vec4 scene = texture2DLod(s_texColor, v_filterUv, 0.0);
    highp vec3 bloom = max(texture2DLod(s_bloom, v_filterUv, 0.0).rgb, vec3_splat(0.0)) *
        u_hdrResolve.y;
    if (u_hdrResolve.z > 0.5)
    {
        // Inspection shows the extracted light or the halo alone, without the scene.
        if (u_hdrResolve.z < 1.5)
            bloom = noveltea_bloom_extract(scene.rgb);
        scene = vec4_splat(0.0);
    }
    gl_FragColor = noveltea_hdr_resolve(scene, bloom, u_hdrResolve.x);
}
