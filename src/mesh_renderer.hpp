#pragma once
#include "mesh.hpp"
#include "materials.hpp"
#include "vk_context.hpp"

#include <glm/glm.hpp>

namespace photon {

// Push constants consumed by mesh.vert / mesh.frag (must match the shader layout).
struct MeshPush {
    glm::mat4 mvp;       // proj * view (model = identity)
    glm::vec4 light_dir; // xyz = world-space direction TO the light; w unused
    glm::vec4 params;    // x = ambient, y = light intensity, z = clip_y, w = alpha (ghosted)
    glm::vec4 eye_mode;  // xyz = world-space eye, w = mode (0 lit, 1 contour,
                         // 2 only verts with color.b == 0, 3 only color.b != 0)
    glm::mat4 preview{1.0f}; // live edit preview for verts flagged alpha==0
};

// Environment uniform consumed by mesh.frag (set 0, binding 0). sh[] is the
// cosine-convolved irradiance SH of the active HDRI; params.x = IBL on,
// params.y = intensity, params.z = rotation about +Z (radians), params.w =
// scene radius (triplanar imperfection tile scale). mat_* mirror the preset
// table in materials.hpp: albedo.rgb LINEAR; mr = metallic, roughness,
// imperfection strength. std140-safe (vec4 arrays only).
struct EnvUbo {
    glm::vec4 sh[9];
    glm::vec4 params;
    glm::vec4 knobs; // x = HDRI saturation, y = ambient white fill
    glm::vec4 mat_albedo[kMaterialCount];
    glm::vec4 mat_mr[kMaterialCount]; // w = relative emission
};
static_assert(kMaterialCount == 19, "Update mesh.frag and rt.rchit material tables together");

// Rasterizes a triangle mesh with simple Lambert/half-Lambert shading into the
// HDR target. Follows PointRenderer exactly: init builds the pipeline+layout,
// upload makes device-local VBO+IBO via a staging copy, draw binds + indexed-draws.
class MeshRenderer {
public:
    void init(VkContext& ctx);
    void shutdown(VkContext& ctx);

    // (Re)upload a mesh to device-local vertex + index buffers, and its
    // imported material table (Mesh::materials) to the storage buffer
    // mesh.frag reads at binding 2. Synchronous.
    void upload(VkContext& ctx, const Mesh& mesh);

    // Lit: opaque fill. Ghost: alpha-blended, depth-write-off (GHOSTED mode;
    // set push.params.w to the fill alpha) — depth-tested LEQUAL so it composes
    // over its own DepthOnly prepass. DepthOnly: writes depth, no color (drives
    // SSAO in ghosted mode).
    enum class Pipe { Lit, Ghost, DepthOnly };
    void draw(VkCommandBuffer cmd, const MeshPush& push, Pipe pipe = Pipe::Lit);
    // Draw only these index runs (x = first index, y = index count): one
    // part's triangles, e.g. the selection tint (Ghost pipe, mode 4).
    void draw_runs(VkCommandBuffer cmd, const MeshPush& push, Pipe pipe,
                   const std::vector<glm::uvec2>& runs);

    // Record an update of the environment UBO. Call OUTSIDE any render pass
    // (right after begin_frame); cheap enough to run every frame.
    void update_env(VkCommandBuffer cmd, const EnvUbo& env);

    bool ready() const {
        return pipeline_ != VK_NULL_HANDLE && index_count_ > 0;
    }
    VkBuffer vbo() const { return vbo_; }

    // Packed imperfection maps (R = smudges, G = scratches, B = metal grain),
    // built once in init; the path tracer binds the same texture.
    VkImageView imperfection_view() const { return imp_view_; }
    VkSampler imperfection_sampler() const { return imp_sampler_; }

private:
    VkPipeline create_pipeline(VkContext& ctx, Pipe variant);
    void bind(VkCommandBuffer cmd, const MeshPush& push, Pipe pipe);
    void destroy_buffers();
    void upload_materials(VkContext& ctx, const std::vector<ImportedMaterial>& table);

    VkDevice device_ = VK_NULL_HANDLE;
    VmaAllocator allocator_ = nullptr;
    VkFormat color_format_{};
    VkFormat depth_format_{};

    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    VkPipeline pipeline_ = VK_NULL_HANDLE;
    VkPipeline pipeline_ghost_ = VK_NULL_HANDLE;
    VkPipeline pipeline_depth_ = VK_NULL_HANDLE;

    VkDescriptorSetLayout dsl_ = VK_NULL_HANDLE;
    VkDescriptorPool dpool_ = VK_NULL_HANDLE;
    VkDescriptorSet dset_ = VK_NULL_HANDLE;
    VkBuffer ubo_ = VK_NULL_HANDLE;
    VmaAllocation ubo_alloc_ = nullptr;
    // Imported material table (GpuImportedMaterials, fixed size, binding 2)
    // and the last contents uploaded, so an unchanged table costs nothing.
    VkBuffer mat_buf_ = VK_NULL_HANDLE;
    VmaAllocation mat_alloc_ = nullptr;
    std::vector<ImportedMaterial> mat_uploaded_;

    VkImage imp_image_ = VK_NULL_HANDLE; // combined imperfection maps (RGBA8)
    VmaAllocation imp_alloc_ = nullptr;
    VkImageView imp_view_ = VK_NULL_HANDLE;
    VkSampler imp_sampler_ = VK_NULL_HANDLE;

    VkBuffer vbo_ = VK_NULL_HANDLE;
    VmaAllocation vbo_alloc_ = nullptr;
    VkBuffer ibo_ = VK_NULL_HANDLE;
    VmaAllocation ibo_alloc_ = nullptr;
    uint32_t index_count_ = 0;
};

} // namespace photon
