#ifndef GLDX_ANIM_CLOTHPROXY_H
#define GLDX_ANIM_CLOTHPROXY_H

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "gldx/anim/ClothCollision.h"
#include "gldx/anim/RigProfile.h"
#include "gldx/anim/Skeleton.h"
#include "gldx/anim/SkinnedVertex.h"

namespace gldx {

struct OrientedBox {
    glm::vec3 center{0.0f};
    glm::vec3 axes[3]{glm::vec3(1, 0, 0), glm::vec3(0, 1, 0), glm::vec3(0, 0, 1)};
    glm::vec3 halfExtents{0.0f};
    glm::mat4 boneMatrix{1.0f};
    int bone = -1;
};

struct ClothProxySet {
    std::vector<Capsule> capsules;
    std::vector<OrientedBox> boxes;
};

struct ClothMeshBinding {
    std::uint32_t meshIndex = 0;
    std::vector<std::uint32_t> vertices;
    std::vector<std::uint32_t> triangles;
};

struct ClothPatchBinding {
    std::vector<std::uint32_t> renderVertices;
    std::vector<std::uint32_t> renderTriangles;
    std::vector<std::uint32_t> simulationVertices;
    std::vector<std::uint32_t> simulationTriangles;
    std::vector<std::array<float, 3>> barycentric;
    std::vector<std::array<std::uint32_t, 3>> renderSimulationTriangles;
};

struct ProxyFitResult {
    ClothProxySet proxies;
    std::size_t vertexCount = 0;
    std::string warning;
};

struct ClothPenetrationStats {
    int triangleContacts = 0;
    float maxDepth = 0.0f;
    float p95Depth = 0.0f;
    float unresolved = 0.0f;
};

// restWorld maps bind space to posed bone space; posedWorld carries the bone's
// already-metre-space world origin. unitScale converts bind-space offsets only.
// Vertices and matrices share the mesh/bind space produced by ModelLoader.
[[nodiscard]] ProxyFitResult FitSleeveProxy(const std::vector<SkinnedVertex>& vertices,
                                           const std::vector<std::uint32_t>& indices,
                                           int bone, const glm::mat4& restWorld,
                                           const glm::mat4& posedWorld, float unitScale);

[[nodiscard]] ClothProxySet BuildBodyProxySet(const Skeleton& skeleton, const RigProfile& rig,
                                              const std::vector<glm::mat4>& world);

[[nodiscard]] ClothProxySet TransformProxySet(const ClothProxySet& source, const glm::mat4& delta);

// Samples triangle centroids and edge midpoints. unresolved is the fraction of
// nondegenerate, valid triangles having at least one penetrating sample.
[[nodiscard]] ClothPenetrationStats MeasureTrianglePenetration(
    const std::vector<glm::vec3>& vertices, const std::vector<std::uint32_t>& triangles,
    const ClothProxySet& proxies, float clothThickness = 0.003f);

[[nodiscard]] glm::vec3 ClosestPointOnObb(const glm::vec3& p, const OrientedBox& box) noexcept;
[[nodiscard]] float SignedDistanceToObb(const glm::vec3& p, const OrientedBox& box) noexcept;
[[nodiscard]] std::string ClothProxySelfTest();

}  // namespace gldx

#endif  // GLDX_ANIM_CLOTHPROXY_H
