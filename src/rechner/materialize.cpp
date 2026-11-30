#include "materialize.hpp"
#include "materials.hpp"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <exception>
#include <map>
#include <set>
#include <sstream>
#include <unordered_set>
#include <utility>

namespace photon::rechner {

namespace {

RenderLod max_lod(RenderLod a, RenderLod b) {
    return static_cast<unsigned>(a) >= static_cast<unsigned>(b) ? a : b;
}

std::string trim_lower(std::string text) {
    const auto non_space = [](unsigned char c) { return !std::isspace(c); };
    const auto first = std::find_if(text.begin(), text.end(), non_space);
    const auto last = std::find_if(text.rbegin(), text.rend(), non_space).base();
    text = first < last ? std::string(first, last) : std::string{};
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return text;
}

std::string source_order_key(const GeometryAsset& asset) {
    return asset.uri + "\x1f" + trim_lower(asset.format) + "\x1f" +
           trim_lower(asset.sha256) + (asset.exact_cad ? "\x1f" "1" : "\x1f" "0");
}

glm::dmat4 pose_matrix(const Pose& pose) {
    glm::dmat4 out = glm::mat4_cast(pose.orientation);
    out[3] = glm::dvec4(pose.origin, 1.0);
    return out;
}

bool finite(double value) { return std::isfinite(value); }

bool finite(const glm::dvec4& value) {
    return finite(value.x) && finite(value.y) && finite(value.z) && finite(value.w);
}

bool finite(const glm::vec3& value) {
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

bool finite(const glm::dmat4& value) {
    for (int column = 0; column < 4; ++column)
        if (!finite(value[column])) return false;
    return true;
}

struct TransformAnalysis {
    bool valid = false;
    bool nonuniform = false;
    std::string diagnostic;
};

TransformAnalysis analyze_asset_transform(const glm::dmat4& matrix, double tolerance) {
    TransformAnalysis out;
    tolerance = std::max(tolerance, 1e-12);
    if (!finite(matrix)) {
        out.diagnostic = "asset-to-component transform contains non-finite values";
        return out;
    }
    if (std::abs(matrix[0][3]) > tolerance || std::abs(matrix[1][3]) > tolerance ||
        std::abs(matrix[2][3]) > tolerance || std::abs(matrix[3][3] - 1.0) > tolerance) {
        out.diagnostic = "asset-to-component transform is not affine";
        return out;
    }

    const glm::dvec3 axes[3] = {glm::dvec3(matrix[0]), glm::dvec3(matrix[1]),
                                glm::dvec3(matrix[2])};
    const double lengths[3] = {glm::length(axes[0]), glm::length(axes[1]),
                               glm::length(axes[2])};
    const double largest = std::max({lengths[0], lengths[1], lengths[2]});
    if (!finite(largest) || *std::min_element(std::begin(lengths), std::end(lengths)) <=
                                tolerance) {
        out.diagnostic = "asset-to-component transform is singular";
        return out;
    }
    for (int a = 0; a < 3; ++a) {
        for (int b = a + 1; b < 3; ++b) {
            const double scale = std::max(1.0, lengths[a] * lengths[b]);
            if (std::abs(glm::dot(axes[a], axes[b])) > tolerance * scale) {
                out.diagnostic = "asset-to-component transform contains shear";
                return out;
            }
        }
    }
    const double smallest = *std::min_element(std::begin(lengths), std::end(lengths));
    out.nonuniform = largest - smallest > tolerance * std::max(1.0, largest);
    out.valid = true;
    return out;
}

bool prepare_loaded_mesh(EditMesh* mesh, std::string* diagnostic) {
    if (mesh->pos.empty() || mesh->tris.empty()) {
        *diagnostic = "loader returned empty geometry";
        return false;
    }
    for (const glm::vec3& point : mesh->pos) {
        if (!finite(point)) {
            *diagnostic = "loader returned a non-finite vertex";
            return false;
        }
    }
    for (const glm::uvec3& triangle : mesh->tris) {
        if (triangle.x >= mesh->pos.size() || triangle.y >= mesh->pos.size() ||
            triangle.z >= mesh->pos.size()) {
            *diagnostic = "loader returned a triangle with an invalid vertex index";
            return false;
        }
    }

    std::vector<std::uint32_t> face_seeds;
    if (mesh->tri_face.size() == mesh->tris.size()) face_seeds = mesh->tri_face;
    std::vector<std::uint32_t> solid_seeds;
    if (mesh->tri_solid.size() == mesh->tris.size() &&
        std::none_of(mesh->tri_solid.begin(), mesh->tri_solid.end(),
                     [](std::uint32_t id) { return id == EditMesh::kNone; }))
        solid_seeds = mesh->tri_solid;
    else
        mesh->tri_solid.clear();

    mesh->tri_material.resize(mesh->tris.size(), 0);
    mesh->rebuild_topology(30.0f, face_seeds.empty() ? nullptr : &face_seeds,
                           solid_seeds.empty() ? nullptr : &solid_seeds);
    if (mesh->solid_count == 0 || mesh->tri_solid.size() != mesh->tris.size()) {
        *diagnostic = "loader geometry could not produce stable solid identity";
        return false;
    }
    return true;
}

bool effective_enabled(const AssemblyDocument& document, const ComponentInstance& instance,
                       bool* out, std::string* diagnostic) {
    *out = true;
    const ComponentInstance* current = &instance;
    std::unordered_set<Id> seen;
    while (current) {
        if (!seen.insert(current->id).second) {
            *diagnostic = "instance hierarchy contains a cycle at " +
                          std::to_string(current->id);
            return false;
        }
        *out = *out && current->enabled;
        if (current->parent_instance == kInvalidId) return true;
        current = document.instance(current->parent_instance);
        if (!current) {
            *diagnostic = "instance hierarchy references a missing parent";
            return false;
        }
    }
    return true;
}

bool collection_visibility(const AssemblyDocument& document, Id collection_id, bool* visible,
                           std::vector<Id>* path, std::string* diagnostic) {
    *visible = true;
    path->clear();
    std::unordered_set<Id> seen;
    Id current = collection_id;
    while (current != kInvalidId) {
        if (!seen.insert(current).second) {
            *diagnostic = "collection hierarchy contains a cycle at " +
                          std::to_string(current);
            return false;
        }
        const Collection* collection = document.collection(current);
        if (!collection) {
            *diagnostic = "collection hierarchy references missing collection " +
                          std::to_string(current);
            return false;
        }
        path->push_back(collection->id);
        *visible = *visible && collection->visible;
        current = collection->parent;
    }
    std::reverse(path->begin(), path->end());
    return true;
}

void add_diagnostic(RenderPlan* plan, RenderDiagnosticSeverity severity,
                    const std::string& code, Id instance_id,
                    const std::string& asset_key, const std::string& message) {
    plan->diagnostics.push_back({severity, code, instance_id, asset_key, message});
}

bool is_excluded(InstanceRenderState state) {
    return state == InstanceRenderState::Disabled || state == InstanceRenderState::Hidden;
}

} // namespace

GeometryLoadResult GeometryLoadResult::success(EditMesh mesh,
                                                const glm::dmat4& asset_to_component) {
    GeometryLoadResult out;
    out.ready = true;
    out.mesh = std::move(mesh);
    out.asset_to_component = asset_to_component;
    return out;
}

GeometryLoadResult GeometryLoadResult::failure(std::string diagnostic) {
    GeometryLoadResult out;
    out.diagnostic = std::move(diagnostic);
    return out;
}

bool RenderPlan::complete() const {
    return std::all_of(instances.begin(), instances.end(), [](const RenderInstancePlan& item) {
        return item.state == InstanceRenderState::Ready || is_excluded(item.state);
    });
}

std::size_t RenderPlan::renderable_instance_count() const {
    return static_cast<std::size_t>(std::count_if(
        instances.begin(), instances.end(), [](const auto& item) { return item.renderable; }));
}

std::string stable_geometry_asset_key(const GeometryAsset& asset) {
    const std::string hash = trim_lower(asset.sha256);
    // One file can hold several bodies: "part.carbon-part#F5" names one of
    // them. The hash is the file's, so the fragment is part of the identity;
    // without it every body of a part would share the first one's mesh.
    if (!hash.empty()) {
        const std::size_t fragment = asset.uri.rfind('#');
        return "sha256:" + hash +
               (fragment == std::string::npos ? std::string() : asset.uri.substr(fragment));
    }
    if (asset.uri.empty()) return {};
    return "uri:" + asset.uri + "\x1f" "format:" + trim_lower(asset.format);
}

RenderPlan build_render_plan(const AssemblyDocument& document, const GeometryLoader& loader,
                             const RenderPlanOptions& options) {
    RenderPlan plan;
    std::vector<const ComponentInstance*> ordered;
    ordered.reserve(document.instances.size());
    for (const ComponentInstance& instance : document.instances) ordered.push_back(&instance);
    std::sort(ordered.begin(), ordered.end(), [](const auto* a, const auto* b) {
        if (a->id != b->id) return a->id < b->id;
        if (a->definition_key != b->definition_key)
            return a->definition_key < b->definition_key;
        return a->name < b->name;
    });

    struct AssetGroup {
        GeometryAsset source;
        std::string source_key;
        RenderLod lod = RenderLod::Proxy;
        bool should_load = false;
        std::vector<std::size_t> instances;
    };
    std::map<std::string, AssetGroup> groups;

    for (const ComponentInstance* source_instance : ordered) {
        RenderInstancePlan item;
        item.instance_id = source_instance->id;
        item.parent_instance_id = source_instance->parent_instance;
        item.collection_id = source_instance->collection;
        item.definition_key = source_instance->definition_key;
        item.instance_name = source_instance->name;
        item.own_enabled = source_instance->enabled;
        item.requested_lod = options.default_lod;

        std::string hierarchy_diagnostic;
        const bool pose_ok =
            document.world_pose(source_instance->id, &item.world_pose, &hierarchy_diagnostic);
        bool enabled_ok = effective_enabled(document, *source_instance,
                                            &item.effective_enabled, &hierarchy_diagnostic);
        std::string collection_diagnostic;
        const bool collection_ok = collection_visibility(
            document, source_instance->collection, &item.collection_visible,
            &item.collection_path, &collection_diagnostic);
        const ComponentDefinition* definition = document.definition(item.definition_key);
        if (definition) item.materials = definition->materials;

        if (definition && options.select_lod) {
            try {
                item.requested_lod = options.select_lod(*definition, *source_instance);
            } catch (const std::exception& e) {
                add_diagnostic(&plan, RenderDiagnosticSeverity::Warning,
                               "LOD_SELECTOR_FAILED", item.instance_id, {}, e.what());
            } catch (...) {
                add_diagnostic(&plan, RenderDiagnosticSeverity::Warning,
                               "LOD_SELECTOR_FAILED", item.instance_id, {},
                               "LOD selector threw an unknown exception");
            }
        }

        if (!pose_ok || !enabled_ok) {
            item.state = InstanceRenderState::InvalidHierarchy;
            item.effective_enabled = false;
            item.diagnostic = hierarchy_diagnostic;
            add_diagnostic(&plan, RenderDiagnosticSeverity::Error,
                           "INSTANCE_HIERARCHY_INVALID", item.instance_id, {},
                           item.diagnostic);
        } else if (!collection_ok) {
            item.state = InstanceRenderState::InvalidCollection;
            item.collection_visible = false;
            item.diagnostic = collection_diagnostic;
            add_diagnostic(&plan, RenderDiagnosticSeverity::Error,
                           "COLLECTION_HIERARCHY_INVALID", item.instance_id, {},
                           item.diagnostic);
        } else if (!definition) {
            item.state = InstanceRenderState::MissingDefinition;
            item.diagnostic = "component definition '" + item.definition_key + "' is missing";
            const auto severity = item.effective_enabled && item.collection_visible
                                      ? RenderDiagnosticSeverity::Error
                                      : RenderDiagnosticSeverity::Warning;
            add_diagnostic(&plan, severity, "DEFINITION_MISSING", item.instance_id, {},
                           item.diagnostic);
        } else {
            item.asset_key = stable_geometry_asset_key(definition->geometry);
            if (item.asset_key.empty() && definition->kind == ComponentKind::Assembly) {
                // A group carries its children and has nothing of its own to
                // draw: that is not a missing asset.
                item.state = item.effective_enabled ? InstanceRenderState::Hidden
                                                    : InstanceRenderState::Disabled;
                item.diagnostic = "group: no geometry of its own";
            } else if (item.asset_key.empty()) {
                // A part that would not be shown anyway (disabled, or in a
                // hidden collection: a wall supply kept for the BOM) does not
                // need geometry and must not hold back the parts that have it.
                item.state = !item.effective_enabled ? InstanceRenderState::Disabled
                             : !item.collection_visible ? InstanceRenderState::Hidden
                             : InstanceRenderState::MissingAsset;
                item.diagnostic = "definition has no geometry URI or content hash";
                const auto severity = item.effective_enabled && item.collection_visible
                                          ? RenderDiagnosticSeverity::Error
                                          : RenderDiagnosticSeverity::Warning;
                add_diagnostic(&plan, severity, "GEOMETRY_ASSET_MISSING", item.instance_id,
                               {}, item.diagnostic);
            } else {
                auto [group_it, inserted] = groups.try_emplace(item.asset_key);
                AssetGroup& group = group_it->second;
                const std::string candidate_key = source_order_key(definition->geometry);
                if (inserted || candidate_key < group.source_key) {
                    group.source = definition->geometry;
                    group.source_key = candidate_key;
                }
                group.lod = max_lod(group.lod, item.requested_lod);
                group.instances.push_back(plan.instances.size());
                const bool eligible = (item.effective_enabled || options.preload_disabled) &&
                                      (item.collection_visible || options.preload_hidden);
                group.should_load = group.should_load || eligible;
                if (!item.effective_enabled) {
                    item.state = InstanceRenderState::Disabled;
                    item.diagnostic = "disabled by instance hierarchy";
                } else if (!item.collection_visible) {
                    item.state = InstanceRenderState::Hidden;
                    item.diagnostic = "hidden by collection hierarchy";
                } else {
                    item.state = InstanceRenderState::AssetDeferred;
                    item.diagnostic = "geometry asset has not been loaded";
                }
            }
        }
        plan.instances.push_back(std::move(item));
    }

    plan.assets.reserve(groups.size());
    std::map<std::string, std::size_t> asset_indices;
    for (auto& [key, group] : groups) {
        RenderAssetPlan asset;
        asset.key = key;
        asset.source = group.source;
        asset.requested_lod = group.lod;
        asset.load_requested = group.should_load && options.load_assets;
        for (std::size_t instance_index : group.instances)
            asset.referenced_instances.push_back(plan.instances[instance_index].instance_id);

        if (!group.should_load) {
            asset.diagnostic = "deferred until a referencing instance is enabled and visible";
        } else if (!options.load_assets) {
            asset.diagnostic = "asset loading was disabled for this plan";
        } else if (!loader) {
            asset.state = AssetLoadState::LoadFailed;
            asset.diagnostic = "no geometry loader callback was provided";
        } else {
            GeometryLoadResult loaded;
            try {
                loaded = loader({asset.key, asset.source, asset.requested_lod});
            } catch (const std::exception& e) {
                loaded = GeometryLoadResult::failure(e.what());
            } catch (...) {
                loaded = GeometryLoadResult::failure("geometry loader threw an unknown exception");
            }
            if (!loaded.ready) {
                asset.state = AssetLoadState::LoadFailed;
                asset.diagnostic = loaded.diagnostic.empty()
                                       ? "geometry loader did not return ready geometry"
                                       : std::move(loaded.diagnostic);
            } else {
                const TransformAnalysis transform = analyze_asset_transform(
                    loaded.asset_to_component, options.transform_tolerance);
                if (!transform.valid) {
                    asset.state = AssetLoadState::InvalidTransform;
                    asset.diagnostic = transform.diagnostic;
                } else if (transform.nonuniform &&
                           options.nonuniform_scale_policy == NonUniformScalePolicy::Reject) {
                    asset.state = AssetLoadState::NonUniformScaleRejected;
                    asset.has_nonuniform_scale = true;
                    asset.diagnostic =
                        "non-uniform asset scale rejected; use BakeIntoEditMesh explicitly";
                } else {
                    std::string mesh_diagnostic;
                    if (!prepare_loaded_mesh(&loaded.mesh, &mesh_diagnostic)) {
                        asset.state = AssetLoadState::InvalidGeometry;
                        asset.diagnostic = std::move(mesh_diagnostic);
                    } else {
                        asset.state = AssetLoadState::Ready;
                        asset.has_nonuniform_scale = transform.nonuniform;
                        asset.asset_to_component = loaded.asset_to_component;
                        asset.mesh = std::move(loaded.mesh);
                        asset.diagnostic = transform.nonuniform
                                               ? "non-uniform scale will be baked by EditMesh fallback"
                                               : std::string{};
                    }
                }
            }
        }

        const std::size_t index = plan.assets.size();
        asset_indices.emplace(asset.key, index);
        if (asset.state != AssetLoadState::Ready && asset.load_requested) {
            add_diagnostic(&plan, RenderDiagnosticSeverity::Error, "ASSET_UNREADY", 0,
                           asset.key, asset.diagnostic);
        }
        plan.assets.push_back(std::move(asset));
    }

    for (RenderInstancePlan& item : plan.instances) {
        if (item.asset_key.empty()) continue;
        const auto index = asset_indices.find(item.asset_key);
        if (index == asset_indices.end()) continue;
        item.asset_index = index->second;
        const RenderAssetPlan& asset = plan.assets[item.asset_index];
        if (asset.state == AssetLoadState::Ready)
            item.world_from_asset = pose_matrix(item.world_pose) * asset.asset_to_component;
        if (item.state == InstanceRenderState::Disabled ||
            item.state == InstanceRenderState::Hidden)
            continue;
        switch (asset.state) {
            case AssetLoadState::Ready:
                item.state = InstanceRenderState::Ready;
                item.renderable = true;
                item.diagnostic.clear();
                break;
            case AssetLoadState::Deferred:
                item.state = InstanceRenderState::AssetDeferred;
                item.diagnostic = asset.diagnostic;
                break;
            case AssetLoadState::LoadFailed:
                item.state = InstanceRenderState::AssetLoadFailed;
                item.diagnostic = asset.diagnostic;
                break;
            case AssetLoadState::InvalidGeometry:
                item.state = InstanceRenderState::InvalidGeometry;
                item.diagnostic = asset.diagnostic;
                break;
            case AssetLoadState::InvalidTransform:
                item.state = InstanceRenderState::InvalidTransform;
                item.diagnostic = asset.diagnostic;
                break;
            case AssetLoadState::NonUniformScaleRejected:
                item.state = InstanceRenderState::NonUniformScaleRejected;
                item.diagnostic = asset.diagnostic;
                break;
        }
        if (!item.renderable) {
            add_diagnostic(&plan, RenderDiagnosticSeverity::Error,
                           "INSTANCE_GEOMETRY_UNREADY", item.instance_id, item.asset_key,
                           item.diagnostic);
        }
    }
    return plan;
}

FlattenedAssembly flatten_render_plan(const RenderPlan& plan) {
    FlattenedAssembly out;
    out.complete = plan.complete();
    out.diagnostics = plan.diagnostics;

    std::vector<std::uint32_t> face_seeds;
    std::vector<std::uint32_t> solid_seeds;
    std::uint32_t next_solid = 0;
    auto flatten_error = [&](const RenderInstancePlan& instance, const std::string& message) {
        out.complete = false;
        out.diagnostics.push_back({RenderDiagnosticSeverity::Error, "FLATTEN_FAILED",
                                   instance.instance_id, instance.asset_key, message});
    };

    for (const RenderInstancePlan& instance : plan.instances) {
        if (!instance.renderable) continue;
        if (instance.asset_index >= plan.assets.size()) {
            flatten_error(instance, "renderable instance has no valid asset index");
            continue;
        }
        const RenderAssetPlan& asset = plan.assets[instance.asset_index];
        if (asset.state != AssetLoadState::Ready) {
            flatten_error(instance, "renderable instance references an unready asset");
            continue;
        }
        if (asset.mesh.tri_solid.size() != asset.mesh.tris.size() ||
            asset.mesh.tri_face.size() != asset.mesh.tris.size() ||
            asset.mesh.tri_material.size() != asset.mesh.tris.size()) {
            flatten_error(instance, "ready asset violates EditMesh topology invariants");
            continue;
        }
        const std::uint64_t new_vertex_count =
            static_cast<std::uint64_t>(out.mesh.pos.size()) + asset.mesh.pos.size();
        const std::uint64_t new_solid_count =
            static_cast<std::uint64_t>(next_solid) + asset.mesh.solid_count;
        if (new_vertex_count > std::numeric_limits<std::uint32_t>::max() ||
            new_solid_count > std::numeric_limits<std::uint32_t>::max()) {
            flatten_error(instance, "flattened mesh exceeds 32-bit EditMesh limits");
            continue;
        }

        std::vector<glm::vec3> transformed;
        transformed.reserve(asset.mesh.pos.size());
        bool transform_ok = true;
        for (const glm::vec3& point : asset.mesh.pos) {
            const glm::dvec4 result = instance.world_from_asset * glm::dvec4(point, 1.0);
            if (!finite(result) || std::abs(result.w) < 1e-15) {
                transform_ok = false;
                break;
            }
            const glm::dvec3 cartesian = glm::dvec3(result) / result.w;
            const double limit = std::numeric_limits<float>::max();
            if (std::abs(cartesian.x) > limit || std::abs(cartesian.y) > limit ||
                std::abs(cartesian.z) > limit) {
                transform_ok = false;
                break;
            }
            transformed.emplace_back(cartesian);
        }
        if (!transform_ok) {
            flatten_error(instance, "world transform produced non-finite float geometry");
            continue;
        }
        bool solid_ids_ok = true;
        for (std::uint32_t source_solid : asset.mesh.tri_solid)
            if (source_solid >= asset.mesh.solid_count) solid_ids_ok = false;
        if (!solid_ids_ok) {
            flatten_error(instance, "asset triangle references an invalid source solid");
            continue;
        }

        const std::uint32_t vertex_base = static_cast<std::uint32_t>(out.mesh.pos.size());
        ComponentSolidMapping mapping;
        mapping.instance_id = instance.instance_id;
        mapping.collection_id = instance.collection_id;
        mapping.definition_key = instance.definition_key;
        mapping.asset_key = instance.asset_key;
        mapping.first_triangle = static_cast<std::uint32_t>(out.mesh.tris.size());
        mapping.triangle_count = static_cast<std::uint32_t>(asset.mesh.tris.size());
        mapping.first_solid = next_solid;
        mapping.solid_count = asset.mesh.solid_count;
        mapping.source_to_flat_solid.reserve(asset.mesh.solid_count);

        out.mesh.pos.insert(out.mesh.pos.end(), transformed.begin(), transformed.end());
        const double determinant = glm::determinant(glm::dmat3(instance.world_from_asset));
        const bool reflected = determinant < 0.0;
        // An asset's imported materials (OBJ + MTL) join the flattened table.
        const auto material_remap = out.mesh.adopt_materials(asset.mesh.imported_materials);
        for (std::size_t triangle_index = 0; triangle_index < asset.mesh.tris.size();
             ++triangle_index) {
            glm::uvec3 triangle = asset.mesh.tris[triangle_index] +
                                  glm::uvec3(vertex_base);
            if (reflected) std::swap(triangle.y, triangle.z);
            out.mesh.tris.push_back(triangle);
            std::uint8_t material_id = material_remap[asset.mesh.tri_material[triangle_index]];
            std::string preset = instance.materials.default_preset;
            for (const SolidMaterialOverride& rule : instance.materials.solid_overrides)
                if (rule.source_solid == asset.mesh.tri_solid[triangle_index]) preset = rule.preset;
            if (!preset.empty()) for (int material = 0; material < kMaterialCount; ++material)
                if (preset == kMaterials[material].name) material_id = static_cast<std::uint8_t>(material);
            out.mesh.tri_material.push_back(material_id);
            face_seeds.push_back(asset.mesh.tri_face[triangle_index]);
            solid_seeds.push_back(next_solid + asset.mesh.tri_solid[triangle_index]);
        }
        for (std::uint32_t source_solid = 0; source_solid < asset.mesh.solid_count;
             ++source_solid) {
            mapping.source_to_flat_solid.push_back(next_solid + source_solid);
            out.solid_owners.push_back({true, instance.instance_id, source_solid});
        }
        next_solid += asset.mesh.solid_count;
        out.components.push_back(std::move(mapping));
    }

    out.mesh.rebuild_topology(30.0f, face_seeds.empty() ? nullptr : &face_seeds,
                              solid_seeds.empty() ? nullptr : &solid_seeds);
    return out;
}

FlattenedAssembly materialize_edit_mesh(const AssemblyDocument& document,
                                        const GeometryLoader& loader,
                                        const RenderPlanOptions& options,
                                        RenderPlan* out_plan) {
    RenderPlan plan = build_render_plan(document, loader, options);
    FlattenedAssembly flattened = flatten_render_plan(plan);
    if (out_plan) *out_plan = std::move(plan);
    return flattened;
}

const char* to_string(RenderLod value) {
    switch (value) {
        case RenderLod::Proxy: return "proxy";
        case RenderLod::Preview: return "preview";
        case RenderLod::Full: return "full";
    }
    return "unknown";
}

const char* to_string(AssetLoadState value) {
    switch (value) {
        case AssetLoadState::Deferred: return "deferred";
        case AssetLoadState::Ready: return "ready";
        case AssetLoadState::LoadFailed: return "load_failed";
        case AssetLoadState::InvalidGeometry: return "invalid_geometry";
        case AssetLoadState::InvalidTransform: return "invalid_transform";
        case AssetLoadState::NonUniformScaleRejected: return "nonuniform_scale_rejected";
    }
    return "unknown";
}

const char* to_string(InstanceRenderState value) {
    switch (value) {
        case InstanceRenderState::Ready: return "ready";
        case InstanceRenderState::Disabled: return "disabled";
        case InstanceRenderState::Hidden: return "hidden";
        case InstanceRenderState::MissingDefinition: return "missing_definition";
        case InstanceRenderState::MissingAsset: return "missing_asset";
        case InstanceRenderState::InvalidHierarchy: return "invalid_hierarchy";
        case InstanceRenderState::InvalidCollection: return "invalid_collection";
        case InstanceRenderState::AssetDeferred: return "asset_deferred";
        case InstanceRenderState::AssetLoadFailed: return "asset_load_failed";
        case InstanceRenderState::InvalidGeometry: return "invalid_geometry";
        case InstanceRenderState::InvalidTransform: return "invalid_transform";
        case InstanceRenderState::NonUniformScaleRejected:
            return "nonuniform_scale_rejected";
    }
    return "unknown";
}

} // namespace photon::rechner
