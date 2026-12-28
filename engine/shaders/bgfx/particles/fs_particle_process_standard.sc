$input v_texcoord0

#include "bgfx_shader.sh"
#include "noveltea_shader.sc"
#include "nt_particle_process.sh"

SAMPLER2D(s_emissionMask, 3);
SAMPLER2D(s_collisionMask, 4);

uniform vec4 u_emissionShape;
uniform vec4 u_emissionSize;
uniform vec4 u_maskThreshold;
uniform vec4 u_lifetime;
uniform vec4 u_direction;
uniform vec4 u_spread;
uniform vec4 u_planar;
uniform vec4 u_speed;
uniform vec4 u_startScale;
uniform vec4 u_startRotation;
uniform vec4 u_angularVelocity;
uniform vec4 u_gravity;
uniform vec4 u_acceleration;
uniform vec4 u_damping;
uniform vec4 u_turbulence;
uniform vec4 u_turbulenceScale;
uniform vec4 u_turbulenceSpeed;
uniform vec4 u_scaleOverLife;
uniform vec4 u_rotationOverLife;
uniform vec4 u_speedOverLife;
uniform vec4 u_collisionMode;
uniform vec4 u_collisionRect;
uniform vec4 u_collisionThreshold;
uniform vec4 u_restitution;
uniform vec4 u_impulseResponse;

#define NT_TAU 6.28318530718
#define NT_DEGREES 0.01745329252
#define NT_MASK_PROBES 16

// Channels 32 and up belong to the mask probes.
#define NT_RANDOM_LIFETIME 0.0
#define NT_RANDOM_SPEED 1.0
#define NT_RANDOM_CONE 2.0
#define NT_RANDOM_TURN 3.0
#define NT_RANDOM_SCALE 4.0
#define NT_RANDOM_ROTATION 5.0
#define NT_RANDOM_SPIN 6.0
#define NT_RANDOM_SHAPE 8.0
#define NT_RANDOM_PROBE 32.0

float randomRange(NtParticle particle, vec2 range, float channel)
{
    return mix(range.x, range.y, nt_particle_random(particle, channel));
}

vec3 directionOnSphere(float height, float turn)
{
    float ring = sqrt(max(1.0 - height * height, 0.0));
    return vec3(ring * cos(turn), ring * sin(turn), height);
}

vec3 emissionDirection(NtParticle particle)
{
    vec3 forward = u_direction.xyz;
    float size = length(forward);
    forward = size > 0.000001 ? forward / size : vec3(0.0, 1.0, 0.0);
    float angle = clamp(u_spread.x, 0.0, 180.0) * NT_DEGREES;
    float cone = nt_particle_random(particle, NT_RANDOM_CONE);
    if (u_planar.x > 0.5)
    {
        float turn = angle * (cone * 2.0 - 1.0);
        float s = sin(turn);
        float c = cos(turn);
        return vec3(forward.x * c - forward.y * s, forward.x * s + forward.y * c, forward.z);
    }
    vec3 local = directionOnSphere(mix(1.0, cos(angle), cone),
                                   NT_TAU * nt_particle_random(particle, NT_RANDOM_TURN));
    vec3 helper = abs(forward.z) < 0.9 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);
    vec3 side = normalize(cross(helper, forward));
    return side * local.x + cross(forward, side) * local.y + forward * local.z;
}

// Returns the emitter-space position, with w 0 when a mask offered no place to spawn.
vec4 emissionPoint(NtParticle particle)
{
    int shape = int(u_emissionShape.x + 0.5);
    vec3 size = u_emissionSize.xyz;
    float a = nt_particle_random(particle, NT_RANDOM_SHAPE);
    float b = nt_particle_random(particle, NT_RANDOM_SHAPE + 1.0);
    float c = nt_particle_random(particle, NT_RANDOM_SHAPE + 2.0);
    if (shape == 1)
        return vec4((vec3(a, b, c) - vec3_splat(0.5)) * size, 1.0);
    if (shape == 2)
        return vec4(vec2(cos(NT_TAU * a), sin(NT_TAU * a)) * (sqrt(b) * size.x * 0.5), 0.0, 1.0);
    if (shape == 3)
        return vec4(directionOnSphere(b * 2.0 - 1.0, NT_TAU * a) * (pow(c, 1.0 / 3.0) * size.x * 0.5),
                    1.0);
    if (shape == 4)
        return vec4((a - 0.5) * size.x, 0.0, 0.0, 1.0);
    if (shape == 5)
    {
        // Fixed probe count: an empty or very sparse mask leaves the slot dead.
        vec4 found = vec4_splat(0.0);
        for (int probe = 0; probe < NT_MASK_PROBES; ++probe)
        {
            float channel = NT_RANDOM_PROBE + float(probe) * 2.0;
            vec2 uv = vec2(nt_particle_random(particle, channel),
                           nt_particle_random(particle, channel + 1.0));
            if (found.w < 0.5 && texture2DLod(s_emissionMask, uv, 0.0).r > u_maskThreshold.x)
                found = vec4((uv - vec2_splat(0.5)) * size.xy, 0.0, 1.0);
        }
        return found;
    }
    return vec4(0.0, 0.0, 0.0, 1.0);
}

void applyLifeCurves(inout NtParticle particle)
{
    float t = nt_particle_normalized_age(particle);
    particle.scale = randomRange(particle, u_startScale.xy, NT_RANDOM_SCALE) *
        noveltea_sample_curve(u_scaleOverLife, t);
    particle.rotation = NT_DEGREES *
        (randomRange(particle, u_startRotation.xy, NT_RANDOM_ROTATION) +
         randomRange(particle, u_angularVelocity.xy, NT_RANDOM_SPIN) * particle.age +
         noveltea_sample_curve(u_rotationOverLife, t));
}

NtParticle nt_particle_spawn(NtParticle particle)
{
    vec4 origin = emissionPoint(particle);
    particle.position = nt_emitter_point(origin.xyz);
    particle.velocity = nt_emitter_vector(emissionDirection(particle)) *
        randomRange(particle, u_speed.xy, NT_RANDOM_SPEED);
    particle.lifetime = origin.w > 0.5
        ? max(randomRange(particle, u_lifetime.xy, NT_RANDOM_LIFETIME), 0.0) : 0.0;
    applyLifeCurves(particle);
    return particle;
}

vec3 latticeGradient(vec3 cell)
{
    uint x = uint(int(cell.x) + 32768);
    uint y = uint(int(cell.y) + 32768);
    uint z = uint(int(cell.z) + 32768);
    return directionOnSphere(nt_particle_hash(x, y, z) * 2.0 - 1.0,
                             NT_TAU * nt_particle_hash(y, z, x + 65536u));
}

vec3 simplexCorner(vec3 cell, vec3 offset)
{
    vec3 gradient = latticeGradient(cell);
    float falloff = max(0.5 - dot(offset, offset), 0.0);
    float squared = falloff * falloff;
    return gradient * (squared * squared) -
        offset * (8.0 * squared * falloff * dot(gradient, offset));
}

// Analytic gradient of 3D simplex noise, scaled to roughly unit length.
vec3 simplexGradient(vec3 p)
{
    vec3 cell = floor(p + vec3_splat(dot(p, vec3_splat(1.0 / 3.0))));
    vec3 x0 = p - cell + vec3_splat(dot(cell, vec3_splat(1.0 / 6.0)));
    vec3 g = step(x0.yzx, x0.xyz);
    vec3 l = vec3_splat(1.0) - g;
    vec3 i1 = min(g.xyz, l.zxy);
    vec3 i2 = max(g.xyz, l.zxy);
    return 24.0 * (simplexCorner(cell, x0) +
                   simplexCorner(cell + i1, x0 - i1 + vec3_splat(1.0 / 6.0)) +
                   simplexCorner(cell + i2, x0 - i2 + vec3_splat(1.0 / 3.0)) +
                   simplexCorner(cell + vec3_splat(1.0), x0 - vec3_splat(0.5)));
}

// Both forms are divergence-free, so turbulence swirls particles without bunching them up.
vec3 curlNoise(vec3 position)
{
    vec3 p = position * u_turbulenceScale.x;
    float time = u_simParams.x * u_turbulenceSpeed.x;
    if (u_planar.x > 0.5)
    {
        vec3 gradient = simplexGradient(vec3(p.xy, time));
        return vec3(gradient.y, -gradient.x, 0.0);
    }
    vec3 drift = vec3(0.0, 0.0, time);
    return cross(simplexGradient(p + drift), simplexGradient(p.yzx - drift + vec3_splat(31.7)));
}

// The mask is open where red reaches the threshold. Outside the rectangle everything is open.
float collisionOpenness(vec2 uv)
{
    return nt_particle_mask(s_collisionMask, uv, 1.0).r;
}

void collide(inout NtParticle particle, vec3 previous)
{
    int mode = int(u_collisionMode.x + 0.5);
    vec2 size = u_collisionRect.zw;
    if (mode == 0 || size.x == 0.0 || size.y == 0.0)
        return;
    vec2 uv = (particle.position.xy - u_collisionRect.xy) / size;
    if (collisionOpenness(uv) >= u_collisionThreshold.x)
        return;
    if (mode == 2)
    {
        particle.lifetime = 0.0;
        return;
    }
    // Particles that start inside a solid may leave it.
    if (collisionOpenness((previous.xy - u_collisionRect.xy) / size) < u_collisionThreshold.x)
        return;
    vec2 probe = vec2_splat(1.0 / 128.0);
    vec2 slope = vec2(collisionOpenness(uv + vec2(probe.x, 0.0)) -
                          collisionOpenness(uv - vec2(probe.x, 0.0)),
                      collisionOpenness(uv + vec2(0.0, probe.y)) -
                          collisionOpenness(uv - vec2(0.0, probe.y))) / size;
    vec2 velocity = particle.velocity.xy;
    // A particle past the middle of a wall sees the far side's slope, which would trap it.
    vec2 normal = dot(slope, velocity) < 0.0 ? slope : -velocity;
    normal = normal / max(length(normal), 0.000001);
    float approach = min(dot(velocity, normal), 0.0);
    particle.velocity.xy = velocity - normal * (approach * (1.0 + clamp(u_restitution.x, 0.0, 1.0)));
    particle.position = previous;
}

NtParticle nt_particle_step(NtParticle particle, float dt)
{
    vec3 force = u_gravity.xyz + nt_emitter_vector(u_acceleration.xyz);
    if (u_turbulence.x != 0.0)
        force += curlNoise(particle.position) * u_turbulence.x;
    particle.velocity += force * dt + nt_particle_impulse(particle.position) * u_impulseResponse.x;
    particle.velocity *= exp(-max(u_damping.x, 0.0) * dt);
    applyLifeCurves(particle);
    vec3 previous = particle.position;
    particle.position += particle.velocity *
        (noveltea_sample_curve(u_speedOverLife, nt_particle_normalized_age(particle)) * dt);
    collide(particle, previous);
    return particle;
}

void main()
{
    NtParticle particle = nt_particle_process(v_texcoord0);
    gl_FragData[0] = nt_particle_state0(particle);
    gl_FragData[1] = nt_particle_state1(particle);
    gl_FragData[2] = nt_particle_state2(particle);
}
