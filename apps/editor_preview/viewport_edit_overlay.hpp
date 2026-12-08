#pragma once

#include "viewport_gizmo_3d.hpp"
#include "viewport_gizmo_2d.hpp"

namespace noveltea::editor_preview {

// Local authoring geometry, independent of gameplay input admission.
[[nodiscard]] std::optional<core::WorldPrimitive>
world_attachment_edit_geometry(const core::StageAttachment& attachment);

// Canonical authored YXZ angles for a native quaternion. Rotation gestures
// compose in node-local space, never decompose a sheared world matrix.
[[nodiscard]] Vec3 authored_euler(core::Quaternion rotation);

// One admitted World3D group operation expressed in a shared orthonormal frame.
// Rotation is a signed angle in degrees; Scale uses a strictly positive factor.
// Eligibility is independent of the current delta (including identity).
struct WorldGroupTransformBasis {
    EditTool tool;
    Vec3 axis;
    std::optional<Vec3> second_axis;
    bool uniform_scale = false;
};
[[nodiscard]] bool world_group_transform_eligible(const core::Mat4& parent,
                                                  const core::Transform& local,
                                                  const WorldGroupTransformBasis& basis);
[[nodiscard]] std::optional<core::TransformOverride>
world_group_transform(const core::Mat4& parent, const core::Transform& local, Vec3 centroid,
                      const WorldGroupTransformBasis& basis, float delta);
// Invert the actual scene projection on the admitted translation subspace.
// The displacement is relative to the mouse-down point, not an absolute
// cursor position, so an off-center grab does not jump the pivot.
[[nodiscard]] std::optional<Vec3> world_translation_delta(const core::WorldStageOutputFrame& scene,
                                                          Vec3 pivot,
                                                          const WorldGestureFrame& constraint,
                                                          Vec2 screen_delta);
[[nodiscard]] std::optional<Vec2> project_world_point(const core::WorldStageOutputFrame& output,
                                                      Vec3 world);
[[nodiscard]] std::optional<std::array<Vec2, 2>>
project_world_segment(const core::WorldStageOutputFrame& output, Vec3 a, Vec3 b,
                      std::array<float, 2>* clipped_parameters = nullptr);
[[nodiscard]] std::optional<Vec2> project_canvas_point(const core::CanvasStageOutputFrame& output,
                                                       Vec2 reference);

[[nodiscard]] std::optional<CanvasOutline>
project_canvas_bounds(const core::CanvasStageOutputFrame& output,
                      const core::MountedStageNode& node, Rect bounds);
[[nodiscard]] std::optional<CanvasOutline>
project_world_text_bounds(const core::WorldStageOutputFrame& output,
                          core::StageOccurrenceId occurrence, Rect bounds);
[[nodiscard]] std::vector<core::StageOccurrenceId>
marquee_canvas_nodes(const core::MountedStage& stage, const core::CanvasStageOutputFrame& output,
                     Vec2 start, Vec2 end);
[[nodiscard]] std::vector<core::StageOccurrenceId>
marquee_world_nodes(const core::MountedStage& stage, const core::WorldStageOutputFrame& output,
                    Vec2 start, Vec2 end);

struct ViewportPickOutput {
    const core::CanvasStageOutputFrame& canvas;
    const core::WorldStageOutputFrame* world = nullptr;
    bool surface = false;
    bool include_markers = true;
    // Source UV; missing coverage is not known transparency.
    std::function<std::optional<float>(core::StageOccurrenceId, std::size_t, Vec2)> alpha = {};
    // Effective depth-write policy of the admitted World draw, including
    // evaluated opacity changes. Absent means use its structural policy.
    std::function<bool(core::StageOccurrenceId, std::size_t)> world_transparent = {};
};

[[nodiscard]] const core::MountedStageNode*
pick_viewport_output(const core::StageSnapshot& snapshot, const ViewportPickOutput& output,
                     Rect visible_viewport, Vec2 point);
[[nodiscard]] const core::MountedStageNode*
pick_viewport_node(const core::StageSnapshot& snapshot, std::span<const ViewportPickOutput> outputs,
                   Rect visible_viewport, Vec2 point);
// True when any later visible non-surface output has opaque/visible coverage
// at point, occluding earlier targets and gizmo handles at that location.
[[nodiscard]] bool output_occludes_point(const core::StageSnapshot& snapshot,
                                         std::span<const ViewportPickOutput> outputs,
                                         std::size_t output_index, Rect visible_viewport,
                                         Vec2 point);

// Resolve a visual child to the Room record that authored it. A synthetic
// node or a mounted external Stage is not a Room mutation target.
[[nodiscard]] const core::MountedStageNode* room_authoring_node(const core::MountedStage& stage,
                                                                core::StageOccurrenceId occurrence);

struct RoomSemanticPick {
    core::RoomAuthoringTarget target;
    std::optional<core::RoomPlacementId> placement;
    bool layout_placeholder = false;
    bool operator==(const RoomSemanticPick&) const = default;
};
// Front-to-back semantic candidates. A zero-size rectangle represents a point.
[[nodiscard]] std::vector<RoomSemanticPick>
pick_room_semantics(const core::MountedStage& stage, const ViewportPickOutput& output,
                    Rect selection, std::optional<core::RoomOverlayId> overlay_hit = std::nullopt);
[[nodiscard]] std::optional<RoomSemanticPick>
default_room_semantic_pick(std::span<const RoomSemanticPick> hits, bool exact);
// Camera-projected pointer in normalized Room coordinates. Captured motion
// may extend outside the viewport; clamping belongs to the Room transaction.
[[nodiscard]] std::optional<Vec2>
project_room_normalized_point(const core::CanvasStageOutputFrame& output, Vec2 point,
                              bool captured = false);

// Room geometry intent is normalized in authored Room space, not in a
// synthetic Stage node's local coordinates. A plan is disposable and never
// changes the admitted snapshot or grants external Stage write authority.
struct RoomGeometrySample {
    core::StageTransformSamples transforms;
    core::StageBoundsSamples bounds;
    // Speculative Room-space geometry and placement membership. A provisional
    // split has no authored marker until publication, but its occupants have
    // an independent effective placement for subsequent gestures.
    std::map<core::StageOccurrenceId, Rect> effective_bounds;
    std::map<core::StageOccurrenceId, std::string> placement_groups;
    Vec2 delta{};
    std::optional<Rect> resized;
    bool changed = false;
    void merge(const RoomGeometrySample& next);
};
class RoomGeometryGesture {
public:
    [[nodiscard]] static std::optional<RoomGeometryGesture>
    begin(const core::MountedStage& stage, const core::CanvasStageOutputFrame& output,
          std::span<const core::RoomAuthoringTarget> selection,
          std::optional<BoundsCorner> corner = std::nullopt,
          const RoomGeometrySample* prior = nullptr, std::string_view gesture_id = {});
    [[nodiscard]] std::optional<RoomGeometrySample> sample(Vec2 normalized_delta) const;

private:
    struct Node {
        core::StageOccurrenceId occurrence;
        Vec3 position;
        std::optional<Rect> bounds;
        Rect effective_bounds;
        std::optional<std::string> split_group;
        bool cast = false;
    };
    Size m_size;
    std::vector<Rect> m_source_bounds;
    std::vector<Node> m_nodes;
    std::optional<BoundsCorner> m_corner;
};

struct RoomMountPick {
    core::StageMountSlotId slot;
    core::StageId stage;
    std::optional<core::CompositionId> composition;
};
struct RoomOwnedTargetBounds {
    core::RoomAuthoringTarget target;
    Rect normalized_bounds;
    std::int32_t priority = 0;
};
// Room-owned semantic targets (Hotspots by descending inputOrder, then Anchors)
// take hit priority over mounted Stage slots in explicit Stage-mounted Rooms.
[[nodiscard]] std::optional<core::RoomAuthoringTarget>
pick_room_owned_target(std::span<const RoomOwnedTargetBounds> targets, Rect viewport, Vec2 point);
[[nodiscard]] std::optional<RoomMountPick>
pick_room_mount(const core::StageSnapshot& snapshot, std::span<const ViewportPickOutput> outputs,
                Rect visible_viewport, Vec2 point, const core::RoomId& room);

enum class WorkspaceCameraAction {
    Pan,
    Zoom,
    Orbit,
    Look,
    Fly
};
struct ViewportSnapConfig {
    bool enabled = false;
    float move_step = 8;
    float rotate_step_degrees = 15;
    float scale_step = .1f;
};
[[nodiscard]] bool valid_snap_config(const ViewportSnapConfig& config);
[[nodiscard]] core::StageViewOverride fit_canvas_workspace(core::Canvas2D projection);
// Points are in Stage world coordinates; callers include fallback extents for
// non-renderable occurrences. Empty input leaves the view unchanged.
[[nodiscard]] bool frame_workspace(core::StageViewOverride& view, Rect viewport,
                                   std::span<const Vec3> points);
[[nodiscard]] std::optional<core::StageViewOverride>
frame_canvas_selection(const core::MountedStage& stage, const core::CanvasStageOutputFrame& output,
                       std::span<const core::StageNodeAddress> selection,
                       const std::map<core::StageOccurrenceId, bool>& visibility = {});
[[nodiscard]] std::optional<core::StageViewOverride>
frame_world_selection(const core::MountedStage& stage, const core::WorldStageOutputFrame& output,
                      std::span<const core::StageNodeAddress> selection,
                      const std::map<core::StageOccurrenceId, bool>& visibility = {});
[[nodiscard]] bool navigate_workspace(core::StageViewOverride& view, Rect viewport,
                                      WorkspaceCameraAction action, Vec3 delta,
                                      std::optional<Vec3> orbit_target = std::nullopt,
                                      std::optional<Vec2> zoom_anchor = std::nullopt);

// No authoring service or persisted state is owned by this layer. A gesture
// is tied to the currently published focused document and its mounted node.
class ViewportEditOverlay {
public:
    [[nodiscard]] bool set_snap_config(std::optional<ViewportSnapConfig> config)
    {
        if (config && !valid_snap_config(*config))
            return false;
        m_snap = config;
        return true;
    }
    // An authored Stage grants access only to its direct nodes. A standalone
    // Composition grants access only to the one transient root mount.
    explicit ViewportEditOverlay(std::optional<core::CompositionId> composition = std::nullopt)
        : m_composition_owner(std::move(composition))
    {
    }
    void set_composition_owner(std::optional<core::CompositionId> owner)
    {
        if (m_composition_owner != owner) {
            clear();
            m_composition_owner = std::move(owner);
        }
    }
    [[nodiscard]] bool writable(const core::MountedStage& stage,
                                const core::MountedStageNode& node) const;
    [[nodiscard]] const core::CompositionTransformBinding*
    input_handle(const core::MountedStage& stage, const core::MountedStageNode& node,
                 EditOperation operation) const;
    [[nodiscard]] bool can_transform(const core::MountedStage& stage,
                                     const core::MountedStageNode& node, EditOperation operation,
                                     const core::StageEvaluationSamples* samples = nullptr) const;
    struct Move {
        core::AuthoredStageNodeId source;
        core::StageOccurrenceId occurrence;
        Vec3 position;
        std::optional<Vec3> rotation_degrees;
        std::optional<Vec3> scale;
        std::optional<Vec3> pivot;
    };

    [[nodiscard]] bool begin_canvas_move(const core::MountedStage& stage,
                                         const core::CanvasStageOutputFrame& output,
                                         core::StageOccurrenceId occurrence, Vec2 pointer,
                                         std::uint64_t generation, EditOperation operation = {});
    [[nodiscard]] bool begin_canvas_group_move(const core::MountedStage& stage,
                                               const core::CanvasStageOutputFrame& output,
                                               std::span<const core::StageOccurrenceId> occurrences,
                                               Vec2 pointer, std::uint64_t generation,
                                               EditAxis axis = EditAxis::Free);
    struct BoundsSample {
        core::AuthoredStageNodeId source;
        core::StageOccurrenceId occurrence;
        Rect bounds;
        struct Attachment {
            // A named Input Region, or the node's unique Drop Surface.
            std::optional<core::InputRegionId> region;
            core::WorldPrimitive geometry;
            bool operator==(const Attachment&) const = default;
        };
        std::optional<Attachment> attachment = std::nullopt;
    };
    struct AttachmentHandle {
        BoundsSample::Attachment attachment;
        Vec2 point;
        Vec3 world_point;
        Vec3 world_axis;
        unsigned axis;
        bool maximum;
    };
    [[nodiscard]] std::vector<AttachmentHandle>
    attachment_handles(const core::WorldStageOutputFrame& output,
                       const core::MountedStageNode& node, std::uint64_t generation) const;
    [[nodiscard]] std::optional<AttachmentHandle>
    hit_attachment_handle(const core::WorldStageOutputFrame& output,
                          const core::MountedStageNode& node, std::uint64_t generation,
                          Vec2 pointer, float radius) const;
    [[nodiscard]] bool begin_attachment_resize(const core::MountedStage& stage,
                                               const core::WorldStageOutputFrame& output,
                                               core::StageOccurrenceId occurrence, Vec2 pointer,
                                               const AttachmentHandle& handle,
                                               std::uint64_t generation);
    [[nodiscard]] core::WorldPrimitive
    displayed_attachment_geometry(core::StageOccurrenceId occurrence,
                                  const BoundsSample::Attachment& authored,
                                  std::uint64_t generation) const;
    [[nodiscard]] bool begin_canvas_resize(const core::MountedStage& stage,
                                           const core::CanvasStageOutputFrame& output,
                                           core::StageOccurrenceId occurrence, Vec2 pointer,
                                           BoundsCorner corner, std::uint64_t generation,
                                           bool normalized = false);
    [[nodiscard]] bool begin_world_text_resize(const core::MountedStage& stage,
                                               const core::WorldStageOutputFrame& output,
                                               core::StageOccurrenceId occurrence, Vec2 pointer,
                                               BoundsCorner corner, std::uint64_t generation);
    [[nodiscard]] bool resizing() const noexcept { return m_resize.has_value(); }
    [[nodiscard]] std::optional<BoundsSample> bounds_sample(std::uint64_t generation) const;
    [[nodiscard]] std::optional<BoundsSample> promote_bounds(std::string id,
                                                             std::uint64_t generation);
    [[nodiscard]] std::optional<Rect> displayed_bounds(core::StageOccurrenceId occurrence,
                                                       std::uint64_t generation) const;
    [[nodiscard]] core::StageBoundsSamples displayed_bounds_samples(std::uint64_t generation) const;
    [[nodiscard]] bool begin_world_move(const core::MountedStage& stage,
                                        const core::WorldStageOutputFrame& output,
                                        core::StageOccurrenceId occurrence, Vec2 pointer,
                                        std::uint64_t generation, EditOperation operation = {},
                                        std::optional<Vec3> shared_anchor = {});
    [[nodiscard]] bool begin_world_group_move(const core::MountedStage& stage,
                                              const core::WorldStageOutputFrame& output,
                                              std::span<const core::StageOccurrenceId> occurrences,
                                              Vec2 pointer, std::uint64_t generation,
                                              EditAxis axis = EditAxis::Free,
                                              bool geometric = false);
    struct WorldGroupRoot {
        core::AuthoredStageNodeId source;
        core::StageOccurrenceId occurrence;
        core::Mat4 parent;
        core::Transform local;
    };
    struct WorldGroupSelection {
        Vec3 centroid;
        core::Mat4 frame;
        std::vector<WorldGroupRoot> roots;
        bool rotate_writable = true;
        bool scale_writable = true;
    };
    [[nodiscard]] std::optional<WorldGroupSelection> world_group_selection(
        const core::MountedStage& stage, const core::WorldStageOutputFrame& output,
        std::span<const core::StageOccurrenceId> occurrences, EditOrientation orientation) const;
    [[nodiscard]] static bool
    world_group_operation_eligible(const WorldGroupSelection& selection,
                                   const core::WorldStageOutputFrame& output,
                                   EditOperation operation);
    [[nodiscard]] bool
    begin_world_group_transform(const core::MountedStage& stage,
                                const core::WorldStageOutputFrame& output,
                                std::span<const core::StageOccurrenceId> occurrences, Vec2 pointer,
                                std::uint64_t generation, EditOperation operation);
    [[nodiscard]] bool update(Vec2 pointer, std::uint64_t generation,
                              CanvasModifiers modifiers = {});
    [[nodiscard]] core::StageTransformSamples samples(std::uint64_t generation) const;
    [[nodiscard]] std::optional<Move> release(std::uint64_t generation);
    [[nodiscard]] std::optional<core::TransformOverride> promote(std::string id,
                                                                 std::uint64_t generation);
    struct GroupSample {
        core::AuthoredStageNodeId source;
        core::StageOccurrenceId occurrence;
        core::TransformOverride transform;
    };
    [[nodiscard]] std::vector<GroupSample> group_samples(std::uint64_t generation) const;
    [[nodiscard]] std::vector<GroupSample> promote_group(std::string id, std::uint64_t generation);
    [[nodiscard]] core::StageTransformSamples displayed_samples(std::uint64_t generation) const;
    [[nodiscard]] std::optional<core::StageTransformSamples>
    samples_after_retirement(std::uint64_t generation, const std::vector<std::string>& ids) const;
    void retire_prefix(std::size_t count);
    [[nodiscard]] bool discard_from(std::string_view id);
    [[nodiscard]] bool rebind(const core::StageSnapshot& snapshot, std::uint64_t previous,
                              std::uint64_t next, const std::vector<std::string>& retired);
    void clear() noexcept
    {
        cancel();
        m_released.clear();
    }
    void cancel() noexcept
    {
        m_drags.clear();
        m_resize.reset();
        m_group_driver.reset();
    }
    [[nodiscard]] bool dragging() const noexcept { return !m_drags.empty() || resizing(); }
    struct Readout {
        std::string handle;
        std::string delta_summary;
        bool local_fallback = false;
    };
    [[nodiscard]] std::optional<Readout> readout() const;
    [[nodiscard]] bool local_fallback() const noexcept
    {
        return !m_drags.empty() && m_drags.front().world_frame &&
               m_drags.front().world_frame->local_fallback;
    }
    [[nodiscard]] std::optional<EditorGizmoMesh>
    rotation_sweep(const core::WorldStageOutputFrame& output) const;
    struct CanvasRotationArc {
        Vec2 center;
        Vec2 start;
        float radians;
        core::StageOccurrenceId occurrence;
        core::StageOccurrenceId camera;
    };
    [[nodiscard]] std::optional<CanvasRotationArc> canvas_rotation_arc() const;

private:
    std::optional<ViewportSnapConfig> m_snap;
    std::optional<core::CompositionId> m_composition_owner;
    struct Released {
        std::string id;
        std::uint64_t generation;
        std::vector<GroupSample> samples;
        std::optional<BoundsSample> bounds;
    };
    std::vector<Released> m_released;

    struct Drag {
        Move move;
        Vec3 original;
        core::Transform original_transform;
        Vec2 start;
        core::Mat4 reference_to_parent;
        std::uint64_t generation;
        EditOperation operation;
        float viewport_height;
        std::optional<core::WorldStageOutputFrame> world;
        Vec3 world_anchor;
        Vec3 world_normal;
        Vec3 initial_hit;
        core::Mat4 parent_world = core::identity_matrix;
        core::Mat4 reference_to_world = core::identity_matrix;
        std::optional<core::Quaternion> rotation;
        bool planar_handle = false;
        std::optional<WorldGestureFrame> world_frame;
        float angle_degrees = 0;
        float raw_angle_degrees = 0;
        bool grazing_rotation = false;
        std::optional<CanvasRotationArc> arc;
        std::optional<core::AuthoredStageNodeId> arc_camera_source;
        float canvas_angle = 0;
        float previous_canvas_angle = 0;
        std::optional<Vec2> canvas_scale_direction;
        std::optional<EditAxis> readout_axis;
        bool group_transform = false;
    };
    [[nodiscard]] static std::optional<Drag>
    make_world_drag(Move move, const core::Transform& local, const core::Mat4& parent,
                    const core::WorldStageOutputFrame& output, Vec2 pointer,
                    std::uint64_t generation, EditOperation operation, Vec3 anchor);
    [[nodiscard]] bool update_world_group(Vec2 pointer, CanvasModifiers modifiers);
    std::optional<Drag> m_group_driver;
    [[nodiscard]] bool update_drag(Drag& drag, Vec2 pointer, CanvasModifiers modifiers);
    [[nodiscard]] static core::TransformOverride sample_drag(const Drag& drag);
    [[nodiscard]] static bool changed(const Drag& drag);
    [[nodiscard]] static std::vector<Drag>
    group_roots(const core::MountedStage& stage,
                std::span<const core::StageOccurrenceId> occurrences, std::vector<Drag> candidates);
    std::vector<Drag> m_drags;
    struct Resize {
        BoundsSample sample;
        Rect original;
        Vec2 start;
        core::Mat4 reference_to_local;
        BoundsCorner corner;
        std::uint64_t generation;
        bool normalized;
        Vec2 snap_units_per_local{1, 1};
        struct WorldProjection {
            core::CameraProjection projection;
            core::Mat4 camera_world;
            Rect viewport;
            Vec3 start_local;
        };
        std::optional<WorldProjection> world = std::nullopt;
        struct AttachmentProjection {
            AttachmentHandle handle;
            core::WorldStageOutputFrame output;
        };
        std::optional<AttachmentProjection> attachment = std::nullopt;
    };
    std::optional<Resize> m_resize;
};

} // namespace noveltea::editor_preview
