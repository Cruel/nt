#pragma once

#include "noveltea/core/spatial_stage.hpp"
#include "noveltea/render/editor_gizmo.hpp"

namespace noveltea::editor_preview {

enum class EditTool {
    Select,
    Move,
    Rotate,
    Scale,
    Pivot
};
enum class EditAxis {
    Free,
    X,
    Y,
    Z,
    XY,
    XZ,
    YZ,
    View
};
enum class EditOrientation {
    World,
    Local
};
struct EditOperation {
    EditTool tool = EditTool::Move;
    EditAxis axis = EditAxis::Free;
    EditOrientation orientation = EditOrientation::World;
    bool geometric = false;
    float reference_radius = 80.f;
    // Canvas-only visual-preserving Pivot Edit is distinct from a raw input handle.
    bool compensated_pivot = false;
};

[[nodiscard]] bool valid_world_gizmo_style(const WorldGizmoStyle& style);
[[nodiscard]] bool valid_world_viewport_style(const WorldViewportStyle& style);
[[nodiscard]] float world_gizmo_reference_radius(Rect viewport, float reference_per_logical,
                                                 const WorldGizmoStyle& style);

struct WorldGestureFrame {
    EditOperation operation;
    bool local_fallback = false;
    Vec3 world_axis;
    Vec3 local_rotation_axis;
    EditAxis local_scale_axis = EditAxis::Free;
    Vec3 second_world_axis{};
};

// Decide representability for the complete operation, not for an identity
// delta. The resulting frame is retained for the lifetime of the gesture.
[[nodiscard]] std::optional<WorldGestureFrame>
world_gesture_frame(const core::Mat4& parent, const core::Transform& local, EditOperation operation,
                    std::optional<Vec3> view_axis = {});

// World output poses can contain camera-facing billboard matrices. Rebuild
// the authored hierarchy from its evaluated local TRS layers instead.
[[nodiscard]] std::optional<core::Mat4>
authored_parent_world(const core::MountedStage& stage, const core::WorldStageOutputFrame& output,
                      const core::MountedStageNode& node);

// Camera-only frame using the actual scene projection. No authored draws
// or input regions are copied.
[[nodiscard]] std::optional<core::WorldStageOutputFrame>
world_gizmo_projection(const core::WorldStageOutputFrame& output, Vec3 pivot);

struct GizmoHandle {
    EditOperation operation;
    EditorGizmoMesh mesh;
    int priority;
    bool enabled = true;
    struct Capsule {
        Vec3 a;
        Vec3 b;
        float radius;
    };
    struct Sphere {
        Vec3 center;
        float radius;
    };
    struct Cone {
        Vec3 base;
        Vec3 tip;
        float radius;
    };
    struct Quad {
        std::array<Vec3, 4> corners;
    };
    struct RingBand {
        Vec3 center;
        Vec3 normal;
        float radius;
        float thickness;
    };
    // Analytic primitives conservatively enclose the tessellated surfaces.
    // The actual surface depth is refined against indexed triangles, so a
    // curved proxy cannot steal a pick from a visibly nearer handle.
    using HitShape = std::variant<Sphere, Capsule, Cone, Quad, RingBand>;
    std::vector<Capsule> grazing_capsules;
    std::vector<HitShape> hit_shapes;
    // Shafts are visual guides, not part of the interactive surface.
    std::size_t first_pick_index = 0;
    float pick_padding = 0;
    std::optional<Vec3> projection_pivot;
};
[[nodiscard]] std::vector<GizmoHandle>
world_gizmo(const core::WorldStageOutputFrame& output, Vec3 pivot, const core::Mat4& parent,
            const core::Transform& local, EditOperation operation,
            const WorldGizmoStyle& style = {}, float reference_per_logical = 1.f,
            bool group = false);
[[nodiscard]] std::optional<EditOperation>
pick_world_gizmo(std::span<const GizmoHandle> handles, const core::WorldStageOutputFrame& output,
                 Vec2 pointer);
struct GizmoPickEdge {
    std::array<Vec2, 2> screen;
    std::array<Vec3, 2> world;
    std::array<float, 2> clip_w;
};
[[nodiscard]] std::vector<GizmoPickEdge>
world_gizmo_pick_edges(const GizmoHandle& handle, const core::WorldStageOutputFrame& output);
// Rasterized union of the native handle's direct geometry and padded edge
// regions, in fitted reference coordinates at one logical pixel per row.
[[nodiscard]] std::vector<Rect> world_gizmo_hit_regions(const GizmoHandle& handle,
                                                        const core::WorldStageOutputFrame& output,
                                                        float reference_per_logical);
[[nodiscard]] EditorGizmoMesh world_rotation_sweep(const core::WorldStageOutputFrame& output,
                                                   Vec3 pivot, Vec3 axis, Vec3 start_radial,
                                                   float angle_degrees, bool view_ring,
                                                   float reference_radius = 80.f);
[[nodiscard]] std::vector<Rect> subtract_gizmo_viewport(std::span<const Rect> clips, Rect cover);

struct WorldSelectionBounds {
    core::StageOccurrenceId root;
    std::vector<std::array<Vec3, 2>> edges;
};

struct WorldLightMarker {
    Vec3 anchor;
    Vec2 center;
    float radius;
    float world_radius;
    std::vector<EditorWorldBoundsEdge> edges;
};
struct WorldLightWireEdge {
    Vec3 a;
    Vec3 b;
    bool dashed = false;
};
[[nodiscard]] std::optional<core::Mat4>
world_light_transform(const core::MountedStage& stage, const core::WorldStageOutputFrame& output,
                      const core::MountedStageNode& node);
[[nodiscard]] std::optional<WorldLightMarker>
world_light_marker(const core::WorldStageOutputFrame& output, const core::Mat4& world,
                   core::LightKind kind, float reference_per_logical = 1.f);
[[nodiscard]] std::optional<float>
pick_world_light_marker(const core::WorldStageOutputFrame& output, const WorldLightMarker& marker,
                        const core::SpatialRay& ray, Vec2 pointer);
struct ParticleEmitterGizmoParams {
    int shape = 0; // 0 point, 1 box, 2 circle, 3 sphere, 4 edge, 5 mask-texture rect.
    Vec3 size{100.f, 100.f, 0.f};
    Vec3 direction{0.f, 1.f, 0.f};
};
[[nodiscard]] ParticleEmitterGizmoParams
particle_emitter_gizmo_params(const core::ParticleEmitter& emitter);
[[nodiscard]] std::vector<WorldLightWireEdge>
particle_emitter_wireframe(const core::Mat4& world, const ParticleEmitterGizmoParams& params,
                           float direction_length);
// Outline of one Collider in Stage space. An unbounded World polygon has dashed uprights.
[[nodiscard]] std::vector<WorldLightWireEdge> collider_wireframe(const core::Collider& collider,
                                                                 core::ColliderSpace space,
                                                                 const core::Mat4& world);
[[nodiscard]] std::vector<WorldLightWireEdge>
world_light_wireframe(const core::Mat4& world, const core::Light& light, float icon_radius);
[[nodiscard]] std::vector<WorldSelectionBounds>
world_selection_bounds(const core::MountedStage& stage, const core::WorldStageOutputFrame& output,
                       std::span<const core::StageOccurrenceId> selection);

} // namespace noveltea::editor_preview
