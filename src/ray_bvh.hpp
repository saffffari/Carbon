#pragma once
// Bounding volume hierarchy over an EditMesh's triangles for ray casts: the
// hover pick, the ON-FACE snap and the occlusion dimming all ask "what does
// this ray hit first", every frame, and a brute-force loop over 300k triangles
// made each of those a millisecond or more (occlusion: hundreds of them).
// Built in O(n log n) by median splits on the widest centroid axis; queried
// front to back with a slab test, so a cast costs ~log n boxes.
#include "edit_mesh.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <vector>

namespace photon {

class RayBvh {
public:
    void build(const EditMesh& em);
    void clear();
    bool empty() const { return nodes_.empty(); }
    // Nearest front hit, like EditMesh::raycast (same tolerances), skipping
    // triangles of solids flagged in skip_solid.
    bool raycast(const EditMesh& em, const glm::vec3& ro, const glm::vec3& rd, EditMesh::RayHit* out,
                 const std::vector<uint8_t>* skip_solid = nullptr) const;
    // Built for a mesh of this shape (cheap staleness check).
    bool built_for(const EditMesh& em) const {
        return !nodes_.empty() && tri_count_ == em.tris.size() && vert_count_ == em.pos.size();
    }

private:
    struct Node {
        glm::vec3 lo, hi;
        uint32_t first; // leaf: first index into order_; inner: right child (left is this + 1)
        uint32_t count; // > 0: leaf
    };
    std::vector<Node> nodes_;
    std::vector<uint32_t> order_;
    size_t tri_count_ = 0, vert_count_ = 0;
};

} // namespace photon
