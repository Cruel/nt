// Shared vertex output for the canonical active-text effects.
#define noveltea_text_vertex(position) \
    gl_Position = mul(u_modelViewProj, vec4(position, 1.0)); \
    v_texcoord0 = a_texcoord0; \
    v_color0 = a_color0; \
    v_texcoord1 = a_texcoord1; \
    v_texcoord2 = a_texcoord2
