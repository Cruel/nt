$input a_position
$output v_color0, v_texcoord0, v_particle, v_worldPos

#include "bgfx_shader.sh"
#include "nt_particle_draw.sh"

uniform vec4 u_orientation;
uniform vec4 u_size;
uniform vec4 u_stretch;
uniform vec4 u_flipbookGrid;
uniform vec4 u_flipbookFps;
uniform vec4 u_tint;
uniform vec4 u_colorOverLife;
uniform vec4 u_opacityOverLife;

void main()
{
    NtParticle particle = nt_particle_fetch(a_position.z);
    float t = nt_particle_normalized_age(particle);
    vec2 uv = vec2(a_position.x + 0.5, 0.5 - a_position.y);

    v_worldPos = nt_particle_corner(particle, a_position.xy, u_size.xy * particle.scale,
                                    int(u_orientation.x + 0.5), u_stretch.x);
    gl_Position = nt_particle_clip_position(particle, v_worldPos);

    // Without a frame rate the sheet plays once over the particle's life.
    vec2 grid = max(floor(u_flipbookGrid.xy + vec2_splat(0.5)), vec2_splat(1.0));
    float frames = grid.x * grid.y;
    float frame = u_flipbookFps.x > 0.0 ? particle.age * u_flipbookFps.x
                                        : min(t * frames, frames - 1.0);
    v_texcoord0 = vec4(nt_particle_flipbook(uv, grid, frame + particle.custom), uv);

    vec4 color = noveltea_sample_gradient(u_colorOverLife, t);
    color.rgb *= noveltea_srgb_to_linear(u_tint.rgb);
    color.a *= u_tint.a * noveltea_sample_curve(u_opacityOverLife, t);
    v_color0 = color;
    v_particle = vec4(t, particle.age, particle.seed, particle.custom);
}
