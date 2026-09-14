#pragma once

// Headless bridge from a Rechner document to renderable geometry. This is a
// CPU-side plan: it groups shared assets and records per-instance transforms,
// but does not claim hardware instancing in Carbon's current renderer.

#include "document.hpp"
#include "edit_mesh.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <string>
#include <vector>

namespace photon::rechner {

enum class RenderLod : std::uint8_t { Proxy = 0, Preview = 1, Full = 2 };

enum class NonUniformScalePolicy : std::uint8_t {
    Reject,
    BakeIntoEditMesh,
};

enum class AssetLoadState : std::uint8_t {
    Deferred,
    Ready,
    LoadFailed,
    InvalidGeometry,
    InvalidTransform,
    NonUniformScaleRejected,
};

enum class InstanceRenderState : std::uint8_t {
    Ready,
    Disabled,
    Hidden,
    MissingDefinition,
    MissingAsset,
    InvalidHierarchy,
    InvalidCollection,
    AssetDeferred,
    AssetLoadFailed,
    InvalidGeometry,
    InvalidTransform,
    NonUniformScaleRejected,
};

enum class RenderDiagnosticSeverity : std::uint8_t { Info, Warning, Error };

struct RenderDiagnostic {
    RenderDiagnosticSeverity severity = RenderDiagnosticSeverity::Error;
    std::string code;
    Id instance_id = kInvalidId;
    std::string asset_key;
    std::string message;
};

struct GeometryLoadRequest {
    std::string asset_key;
    GeometryAsset geometry;
    RenderLod lod = RenderLod::Preview;
};

struct GeometryLoadResult {
    bool ready = false;
    EditMesh mesh;
    // Supplier asset coordinates -> component coordinates in millimeters.
    glm::dmat4 asset_to_component{1.0};
    std::string diagnostic;

    static GeometryLoadResult success(EditMesh mesh,
                                      const glm::dmat4& asset_to_component = glm::dmat4(1.0));
    static GeometryLoadResult failure(std::string diagnostic);
};

using GeometryLoader = std::function<GeometryLoadResult(const GeometryLoadRequest&)>;
using LodSelector =
    std::function<RenderLod(const ComponentDefinition&, const ComponentInstance&)>;

struct RenderPlanOptions {
    RenderLod default_lod = RenderLod::Preview;
    LodSelector select_lod;
    // Disabled/hidden assets remain deferred metadata unless explicitly prefetched.
    bool preload_disabled = false;
    bool preload_hidden = false;
    bool load_assets = true;
    NonUniformScalePolicy nonuniform_scale_policy = NonUniformScalePolicy::Reject;
    double transform_tolerance = 1e-9;
};

struct RenderAssetPlan {
    std::string key;
    GeometryAsset source;
    RenderLod requested_lod = RenderLod::Preview;
    AssetLoadState state = AssetLoadState::Deferred;
    bool load_requested = false;
    bool has_nonuniform_scale = false;
    glm::dmat4 asset_to_component{1.0};
    EditMesh mesh;
    std::vector<Id> referenced_instances;
    std::string diagnostic;
};

struct RenderInstancePlan {
    static constexpr std::size_t kNoAsset = std::numeric_limits<std::size_t>::max();

    Id instance_id = kInvalidId;
    Id parent_instance_id = kInvalidId;
    Id collection_id = kInvalidId;
    std::vector<Id> collection_path;
    std::string definition_key;
    std::string instance_name;
    std::string asset_key;
    std::size_t asset_index = kNoAsset;
    Pose world_pose;
    glm::dmat4 world_from_asset{1.0};
    RenderLod requested_lod = RenderLod::Preview;
    bool own_enabled = true;
    bool effective_enabled = true;
    bool collection_visible = true;
    bool renderable = false;
    InstanceRenderState state = InstanceRenderState::AssetDeferred;
    std::string diagnostic;
    ComponentMaterialPolicy materials;
};

struct RenderPlan {
    // Deterministic ordering: assets by stable key and instances by ID.
    std::vector<RenderAssetPlan> assets;
    std::vector<RenderInstancePlan> instances;
    std::vector<RenderDiagnostic> diagnostics;

    bool complete() const;
    std::size_t renderable_instance_count() const;
};

// Content hashes are preferred; URI+format is the explicit fallback.
std::string stable_geometry_asset_key(const GeometryAsset& asset);

RenderPlan build_render_plan(const AssemblyDocument& document,
                             const GeometryLoader& loader,
                             const RenderPlanOptions& options = {});

struct ComponentSolidMapping {
    Id instance_id = kInvalidId;
    Id collection_id = kInvalidId;
    std::string definition_key;
    std::string asset_key;
    std::uint32_t first_triangle = 0;
    std::uint32_t triangle_count = 0;
    std::uint32_t first_solid = 0;
    std::uint32_t solid_count = 0;
    std::vector<std::uint32_t> source_to_flat_solid;
};

struct SolidOwner {
    bool valid = false;
    Id instance_id = kInvalidId;
    std::uint32_t source_solid = EditMesh::kNone;
    Id route_id = kInvalidId;
    std::vector<Id> wire_ids;
    std::vector<Id> net_ids;
    std::string route_color;
    bool bundle_envelope = false;
    double diameter_mm = 0.0;
    double centerline_length_mm = 0.0;
};

struct FlattenedAssembly {
    EditMesh mesh;
    std::vector<ComponentSolidMapping> components;
    std::vector<SolidOwner> solid_owners;
    std::vector<RenderDiagnostic> diagnostics;
    bool complete = true;
};

FlattenedAssembly flatten_render_plan(const RenderPlan& plan);

FlattenedAssembly materialize_edit_mesh(const AssemblyDocument& document,
                                        const GeometryLoader& loader,
                                        const RenderPlanOptions& options = {},
                                        RenderPlan* out_plan = nullptr);

const char* to_string(RenderLod value);
const char* to_string(AssetLoadState value);
const char* to_string(InstanceRenderState value);

} // namespace photon::rechner
