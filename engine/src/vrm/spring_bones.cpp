#include "noveltea/vrm/spring_bones.hpp"

#include "pose_math.hpp"

namespace noveltea::vrm {
using namespace core;
using namespace detail;
namespace {
struct Segment {
    std::size_t spring, joint;
};
struct SpringPlan {
    Hierarchy hierarchy;
    std::vector<Segment> segments;
    std::vector<std::vector<std::uint32_t>> colliders;
};

std::optional<SpringPlan> make_plan(const PreparedModel& model)
{
    auto h = hierarchy(model);
    if (!h)
        return std::nullopt;
    SpringPlan plan{std::move(*h), {}, {}};
    if (!model.spring_bones)
        return plan;
    const auto& bones = *model.spring_bones;
    const auto n = model.nodes.size(), count = bones.springs.size();
    if (count > model_limits::springs || bones.colliders.size() > model_limits::spring_colliders ||
        bones.collider_groups.size() > model_limits::spring_collider_groups)
        return std::nullopt;
    for (const auto& collider : bones.colliders)
        if (collider.node >= n || collider.type > ModelSpringColliderType::Plane ||
            !finite(collider.offset) || !finite(collider.tail) || !finite(collider.normal) ||
            !std::isfinite(collider.radius) || collider.radius < 0 ||
            (collider.type == ModelSpringColliderType::Plane &&
             (collider.inside || length(collider.normal) < 1e-8f)))
            return std::nullopt;
    for (const auto& group : bones.collider_groups)
        for (const auto collider : group.colliders)
            if (collider >= bones.colliders.size())
                return std::nullopt;

    plan.colliders.resize(count);
    std::vector<std::size_t> owner(n, count);
    std::vector<std::optional<Segment>> segment_at(n);
    std::size_t joints = 0, interactions = 0;
    for (std::size_t s = 0; s < count; ++s) {
        const auto& spring = bones.springs[s];
        if (spring.joints.empty() || spring.joints.size() > model_limits::spring_joints - joints ||
            (spring.center && *spring.center >= n))
            return std::nullopt;
        joints += spring.joints.size();
        for (const auto& joint : spring.joints)
            if (joint.node >= n || !std::isfinite(joint.hit_radius) || joint.hit_radius < 0 ||
                !std::isfinite(joint.stiffness) || joint.stiffness < 0 ||
                !std::isfinite(joint.gravity_power) || joint.gravity_power < 0 ||
                !finite(joint.gravity_direction) || !std::isfinite(joint.drag_force) ||
                joint.drag_force < 0 || joint.drag_force > 1)
                return std::nullopt;
        const auto claim = [&](std::size_t node) {
            if (owner[node] != count && owner[node] != s)
                return false;
            owner[node] = s;
            return true;
        };
        if (!claim(spring.joints.front().node))
            return std::nullopt;
        for (std::size_t j = 0; j + 1 < spring.joints.size(); ++j) {
            const auto head = spring.joints[j].node, tail = spring.joints[j + 1].node;
            if (head == tail || segment_at[head])
                return std::nullopt;
            auto node = static_cast<std::size_t>(tail);
            while (node != head) {
                if (node == n || !claim(node))
                    return std::nullopt;
                node = plan.hierarchy.parents[node];
            }
            segment_at[head] = Segment{s, j};
        }
        auto& colliders = plan.colliders[s];
        for (const auto group : spring.collider_groups) {
            if (group >= bones.collider_groups.size())
                return std::nullopt;
            for (const auto collider : bones.collider_groups[group].colliders)
                if (std::ranges::find(colliders, collider) == colliders.end())
                    colliders.push_back(collider);
        }
        interactions += colliders.size() * spring.joints.size();
        if (interactions > model_limits::spring_interactions)
            return std::nullopt;
        if (spring.center) {
            auto node = static_cast<std::size_t>(spring.joints.front().node);
            while (node != n && node != *spring.center)
                node = plan.hierarchy.parents[node];
            if (node == n)
                return std::nullopt;
        }
    }
    for (std::size_t s = 0; s < count; ++s)
        if (const auto center = bones.springs[s].center)
            for (auto node = static_cast<std::size_t>(*center); node != n;
                 node = plan.hierarchy.parents[node])
                if (owner[node] != count && owner[node] != s)
                    return std::nullopt;
    for (const auto node : plan.hierarchy.order)
        if (segment_at[node])
            plan.segments.push_back(*segment_at[node]);
    return plan;
}

struct CenterFrame {
    Mat4 world, inverse;
};
std::optional<std::vector<CenterFrame>> centers(const PreparedSpringBones& bones, const Pose& pose)
{
    std::vector<CenterFrame> result;
    result.reserve(bones.springs.size());
    for (const auto& spring : bones.springs) {
        const auto& world = spring.center ? pose.world[*spring.center] : identity_matrix;
        auto inverse = inverse_affine(world);
        if (!inverse)
            return std::nullopt;
        result.push_back({world, *inverse});
    }
    return result;
}
std::vector<Vec3> spring_heads(const PreparedSpringBones& bones, const Pose& pose)
{
    std::vector<Vec3> result;
    result.reserve(bones.springs.size());
    for (const auto& spring : bones.springs)
        result.push_back(position(pose.world[spring.joints.front().node]));
    return result;
}

struct ColliderFrame {
    Vec3 offset, tail, normal;
    float radius;
};
std::optional<std::vector<ColliderFrame>> collider_frames(const PreparedSpringBones& bones,
                                                          const Pose& pose)
{
    std::vector<ColliderFrame> result;
    result.reserve(bones.colliders.size());
    for (const auto& collider : bones.colliders) {
        const auto& world = pose.world[collider.node];
        ColliderFrame frame{transform_point(world, collider.offset),
                            transform_point(world, collider.tail),
                            {},
                            collider.radius * maximum_scale(world)};
        if (collider.type == ModelSpringColliderType::Plane) {
            const auto inv = inverse_affine(world);
            if (!inv)
                return std::nullopt;
            const auto v = collider.normal;
            frame.normal = normalized({(*inv)[0] * v.x + (*inv)[1] * v.y + (*inv)[2] * v.z,
                                       (*inv)[4] * v.x + (*inv)[5] * v.y + (*inv)[6] * v.z,
                                       (*inv)[8] * v.x + (*inv)[9] * v.y + (*inv)[10] * v.z});
        }
        if (!finite(frame.offset) || !finite(frame.tail) || !std::isfinite(frame.radius))
            return std::nullopt;
        result.push_back(frame);
    }
    return result;
}

// Project directly onto the intersection of the bone-length sphere and a
// collider's contact boundary. Unlike push-then-normalize, a collinear contact
// cannot leave the tail stuck inside a collider forever.
Vec3 limit_direction(Vec3 direction, Vec3 axis, float limit, bool minimum,
                     Vec3 preferred_tangent = {})
{
    limit = std::clamp(limit, -1.f, 1.f);
    const auto cosine = std::clamp(dot(direction, axis), -1.f, 1.f);
    if (minimum ? cosine >= limit - 1e-7f : cosine <= limit + 1e-7f)
        return direction;
    auto tangent = sub(direction, scaled(axis, cosine));
    if (length(tangent) < 1e-6f) {
        tangent = sub(preferred_tangent, scaled(axis, dot(preferred_tangent, axis)));
        if (length(tangent) < 1e-6f)
            tangent = cross(axis, std::abs(axis.x) < 0.8f ? Vec3{1, 0, 0} : Vec3{0, 1, 0});
    }
    return normalized(add(scaled(axis, limit),
                          scaled(normalized(tangent), std::sqrt(std::max(0.f, 1 - limit * limit)))),
                      direction);
}
Vec3 collide(Vec3 direction, Vec3 head, float bone_length, float hit_radius,
             const PreparedSpringCollider& collider, const ColliderFrame& frame)
{
    if (collider.type == ModelSpringColliderType::Plane) {
        const float limit = (hit_radius - dot(sub(head, frame.offset), frame.normal)) / bone_length;
        return limit_direction(direction, frame.normal, limit, true);
    }
    const auto tail = add(head, scaled(direction, bone_length));
    Vec3 closest = frame.offset;
    Vec3 preferred{};
    if (collider.type == ModelSpringColliderType::Capsule) {
        const auto segment = sub(frame.tail, frame.offset);
        const float square = dot(segment, segment);
        if (square > 1e-12f)
            closest = add(
                closest,
                scaled(segment, std::clamp(dot(sub(tail, closest), segment) / square, 0.f, 1.f)));
        preferred = cross(sub(closest, head), segment);
    }
    const auto offset = sub(closest, head);
    const float d = length(offset);
    if (d < 1e-8f)
        return direction; // Concentric spheres have no preferred direction.
    const float radius =
        collider.inside ? std::max(0.f, frame.radius - hit_radius) : frame.radius + hit_radius;
    const float limit =
        (bone_length * bone_length + d * d - radius * radius) / (2 * bone_length * d);
    return limit_direction(direction, scaled(offset, 1 / d), limit, collider.inside, preferred);
}
Vec3 resolve_collisions(Vec3 direction, Vec3 head, float length_world, float radius,
                        const PreparedSpringBones& bones, const std::vector<ColliderFrame>& frames,
                        std::span<const std::uint32_t> indices)
{
    // A capsule's closest point can move after projection, and contacts can
    // interact. Bound the relaxation work even for incompatible colliders.
    for (int pass = 0; pass < 8; ++pass) {
        const auto before = direction;
        for (const auto i : indices)
            direction =
                collide(direction, head, length_world, radius, bones.colliders[i], frames[i]);
        if (length(sub(before, direction)) < 1e-6f)
            break;
    }
    return direction;
}

bool evaluate_tails(const PreparedModel& model, const SpringPlan& plan, Pose& pose,
                    std::span<Vec3> previous, std::span<Vec3> current, Vec3 wind, bool tick)
{
    const auto& bones = *model.spring_bones;
    // Interpolated upstream transforms are sampled before any spring writes.
    // A spring may use its own first joint as center without feeding back its
    // simulated rotation into the coordinate system of the retained tails.
    const auto center = centers(bones, pose);
    if (!center)
        return false;
    const auto frames = tick ? collider_frames(bones, pose)
                             : std::optional<std::vector<ColliderFrame>>{std::in_place};
    if (!frames)
        return false;
    constexpr float dt = static_cast<float>(SpringSimulation::step_seconds);
    for (std::size_t i = 0; i < plan.segments.size(); ++i) {
        const auto [s, j] = plan.segments[i];
        const auto& spring = bones.springs[s];
        const auto& joint = spring.joints[j];
        const auto tail_node = spring.joints[j + 1].node;
        const auto head = position(pose.world[joint.node]);
        const auto axis = sub(position(pose.world[tail_node]), head);
        const float bone_length = length(axis);
        if (bone_length < 1e-8f) {
            if (tick)
                previous[i] = current[i] = transform_point((*center)[s].inverse, head);
            continue;
        }
        const auto rest_direction = scaled(axis, 1 / bone_length);
        const auto old_tail = transform_point((*center)[s].world, current[i]);
        auto target = old_tail;
        if (tick) {
            // Both retained positions use the current center frame, so rigid
            // center motion cannot create spurious inertial velocity.
            const auto older_tail = transform_point((*center)[s].world, previous[i]);
            const auto inertia = scaled(sub(old_tail, older_tail), 1 - joint.drag_force);
            const auto stiffness = scaled(rest_direction, joint.stiffness * dt);
            const auto gravity =
                scaled(normalized(joint.gravity_direction, {}), joint.gravity_power);
            target = add(add(old_tail, inertia), add(stiffness, scaled(add(gravity, wind), dt)));
        }
        auto direction = normalized(sub(target, head), rest_direction);
        if (tick) {
            const auto radius = joint.hit_radius * maximum_scale(pose.world[joint.node]);
            direction = resolve_collisions(direction, head, bone_length, radius, bones, *frames,
                                           plan.colliders[s]);
        }
        const auto inv = inverse_affine(pose.parent_world(plan.hierarchy, joint.node));
        if (!inv)
            return false;
        const auto local_delta =
            from_to(transform_vector(*inv, axis), transform_vector(*inv, direction));
        auto& rotation = pose.local[joint.node].rotation;
        rotation = unit(product(local_delta, unit(rotation)));
        if (!pose.refresh_subtree(model, plan.hierarchy, joint.node))
            return false;
        if (tick) {
            previous[i] = current[i];
            // Store the realized position, including any nonuniform parent scale.
            current[i] = transform_point((*center)[s].inverse, position(pose.world[tail_node]));
            if (!finite(current[i]))
                return false;
        }
    }
    return true;
}
} // namespace

bool SpringSimulation::reset(const PreparedModel& model, std::span<const Transform> upstream,
                             const Transform& model_to_world)
{
    const auto plan = make_plan(model);
    const auto root = local_matrix(model_to_world);
    if (!plan || !root)
        return false;
    const auto pose = make_pose(plan->hierarchy, upstream, *root);
    if (!pose)
        return false;
    std::vector<Vec3> tails, heads;
    if (model.spring_bones) {
        const auto& bones = *model.spring_bones;
        const auto center = centers(bones, *pose);
        if (!center)
            return false;
        tails.reserve(plan->segments.size());
        for (const auto [s, j] : plan->segments) {
            const auto tail = bones.springs[s].joints[j + 1].node;
            const auto p = transform_point((*center)[s].inverse, position(pose->world[tail]));
            if (!finite(p))
                return false;
            tails.push_back(p);
        }
        heads = spring_heads(bones, *pose);
    }
    model_ = &model;
    previous_pose_.assign(upstream.begin(), upstream.end());
    previous_root_ = model_to_world;
    previous_heads_ = std::move(heads);
    current_tails_ = tails;
    previous_tails_ = std::move(tails);
    remainder_ = 0;
    return true;
}

std::optional<SpringFrame> SpringSimulation::advance(const PreparedModel& model,
                                                     std::span<const Transform> upstream, double dt,
                                                     Vec3 wind, const Transform& model_to_world)
{
    if (!std::isfinite(dt) || dt < 0 || !finite(wind))
        return std::nullopt;
    if (model_ != &model) {
        if (!reset(model, upstream, model_to_world))
            return std::nullopt;
        return SpringFrame{{upstream.begin(), upstream.end()}, 0, true};
    }
    const auto plan = make_plan(model);
    const auto root = local_matrix(model_to_world);
    if (!plan || !root || plan->segments.size() != current_tails_.size() ||
        previous_pose_.size() != upstream.size())
        return std::nullopt;
    auto pose = make_pose(plan->hierarchy, upstream, *root);
    if (!pose)
        return std::nullopt;
    if (plan->segments.empty())
        return SpringFrame{std::move(pose->local)};
    const auto previous_root = local_matrix(previous_root_);
    if (!previous_root)
        return std::nullopt;
    auto heads = spring_heads(*model.spring_bones, *pose);
    bool teleport = length(sub(position(*root), position(*previous_root))) > teleport_distance;
    for (std::size_t i = 0; i < heads.size(); ++i)
        teleport |= length(sub(heads[i], previous_heads_[i])) > teleport_distance;
    if (teleport) {
        if (!reset(model, upstream, model_to_world))
            return std::nullopt;
        return SpringFrame{{upstream.begin(), upstream.end()}, 0, true};
    }
    auto next = *this;
    if (dt == 0) {
        if (!evaluate_tails(model, *plan, *pose, next.previous_tails_, next.current_tails_, {},
                            false))
            return std::nullopt;
        return SpringFrame{std::move(pose->local)};
    }
    const double elapsed = std::min(dt, max_frame_seconds);
    const double available = remainder_ + elapsed;
    const auto steps = std::min(
        max_substeps, static_cast<unsigned>(std::floor((available + 1e-10) / step_seconds)));
    next.remainder_ = std::max(0.0, available - steps * step_seconds);
    if (next.remainder_ >= step_seconds)
        next.remainder_ = std::fmod(next.remainder_, step_seconds);
    std::vector<Transform> interpolated(upstream.size());
    for (unsigned step = 0; step < steps; ++step) {
        const float fraction = static_cast<float>(
            std::clamp(((step + 1) * step_seconds - remainder_) / elapsed, 0.0, 1.0));
        for (std::size_t i = 0; i < upstream.size(); ++i)
            interpolated[i] = interpolate(previous_pose_[i], upstream[i], fraction);
        const auto tick_root = local_matrix(interpolate(previous_root_, model_to_world, fraction));
        if (!tick_root)
            return std::nullopt;
        auto tick_pose = make_pose(plan->hierarchy, interpolated, *tick_root);
        if (!tick_pose || !evaluate_tails(model, *plan, *tick_pose, next.previous_tails_,
                                          next.current_tails_, wind, true))
            return std::nullopt;
    }
    // Project the most recent tick onto the current animated pose without
    // advancing simulation time or introducing frame-rate dependent velocity.
    if (!evaluate_tails(model, *plan, *pose, next.previous_tails_, next.current_tails_, {}, false))
        return std::nullopt;
    next.previous_pose_.assign(upstream.begin(), upstream.end());
    next.previous_root_ = model_to_world;
    next.previous_heads_ = std::move(heads);
    *this = std::move(next);
    return SpringFrame{std::move(pose->local), steps, false};
}
} // namespace noveltea::vrm
