#ifndef NOVELTEA_NT_PARTICLE_DRAW_SH
#define NOVELTEA_NT_PARTICLE_DRAW_SH

#include "noveltea_shader.sc"
#include "nt_particle_state.sh"

#if BGFX_SHADER_TYPE_VERTEX

SAMPLER2D(s_particleState0, 1);
SAMPLER2D(s_particleState1, 2);
SAMPLER2D(s_particleState2, 3);

uniform vec4 u_particleParams;   // Pool width, height, capacity, seconds per stored age unit.
uniform mat4 u_emitterTransform; // Simulation space to world space.
// [0]: camera right. [1]: camera up. [2]: camera position with w 1, or the direction to an
// orthographic viewer with w 0. All in world space. The w of camera up is negative in 2D Canvas,
// where local y points down.
uniform vec4 u_particleView[3];

#define NT_PARTICLE_BILLBOARD 0
#define NT_PARTICLE_VELOCITY 1
#define NT_PARTICLE_FIXED 2

NtParticle nt_particle_fetch(float index)
{
    float row = floor((index + 0.5) / u_particleParams.x);
    vec2 uv = vec2(index - row * u_particleParams.x + 0.5, row + 0.5) / u_particleParams.xy;
    NtParticle particle = nt_particle_unpack(texture2DLod(s_particleState0, uv, 0.0),
                                             texture2DLod(s_particleState1, uv, 0.0),
                                             texture2DLod(s_particleState2, uv, 0.0),
                                             index, u_particleParams.w);
    if (index >= u_particleParams.z)
        particle.lifetime = 0.0;
    return particle;
}

vec3 nt_particle_vector_to_world(vec3 direction)
{
    return mul(u_emitterTransform, vec4(direction, 0.0)).xyz;
}

// World position of a quad corner. `corner` is in [-0.5, 0.5] with +y up, and `size` is in
// simulation units. `stretch` lengthens velocity-aligned quads by this many seconds of travel.
vec3 nt_particle_corner(NtParticle particle, vec2 corner, vec2 size, int orientation, float stretch)
{
    vec3 center = mul(u_emitterTransform, vec4(particle.position, 1.0)).xyz;
    vec3 axis_x = nt_particle_vector_to_world(vec3(1.0, 0.0, 0.0));
    vec3 axis_y = nt_particle_vector_to_world(vec3(0.0, 1.0, 0.0));
    if (u_particleView[1].w < 0.0)
        axis_y = -axis_y;
    if (orientation != NT_PARTICLE_FIXED)
    {
        float world_scale = length(axis_x);
        axis_x = u_particleView[0].xyz * world_scale;
        axis_y = u_particleView[1].xyz * world_scale;
        vec3 travel = nt_particle_vector_to_world(particle.velocity);
        vec3 to_viewer = u_particleView[2].xyz - center * u_particleView[2].w;
        vec3 side = cross(travel, to_viewer);
        // Without a usable direction the quad stays a billboard.
        if (orientation == NT_PARTICLE_VELOCITY && dot(side, side) > 0.000000000001)
        {
            axis_x = normalize(side) * world_scale;
            axis_y = normalize(travel) * world_scale;
            size.y += length(particle.velocity) * stretch;
        }
    }
    float s = sin(particle.rotation);
    float c = cos(particle.rotation);
    vec2 local = corner * size;
    local = vec2(local.x * c - local.y * s, local.x * s + local.y * c);
    return center + axis_x * local.x + axis_y * local.y;
}

// Dead particles collapse to one point outside the clip volume.
vec4 nt_particle_clip_position(NtParticle particle, vec3 world_position)
{
    return nt_particle_alive(particle) ? mul(u_modelViewProj, vec4(world_position, 1.0))
                                       : vec4(2.0, 2.0, 2.0, 1.0);
}

// Texture coordinates of one sprite sheet cell, row by row from the top left.
vec2 nt_particle_flipbook(vec2 uv, vec2 grid, float frame)
{
    vec2 cells = max(floor(grid + vec2_splat(0.5)), vec2_splat(1.0));
    float wrapped = mod(floor(frame), cells.x * cells.y);
    float row = floor((wrapped + 0.5) / cells.x);
    return (vec2(wrapped - row * cells.x, row) + uv) / cells;
}

#else

#include "noveltea_visual_mask.sc"

uniform vec4 u_outputPipeline;

// Premultiplied output for the active pipeline, from straight-alpha linear light.
vec4 nt_particle_output(vec4 straight_linear_rgba, vec2 quad_uv, vec3 world_position)
{
    straight_linear_rgba.a *= noveltea_visual_mask(quad_uv, world_position) *
        (1.0 - u_visualMask[4].w);
    return noveltea_output_from_linear(straight_linear_rgba, u_outputPipeline);
}

#endif

#endif // NOVELTEA_NT_PARTICLE_DRAW_SH
