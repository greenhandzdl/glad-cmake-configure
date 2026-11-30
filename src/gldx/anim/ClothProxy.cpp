module;

#include "gldx/gmf.hpp"

#include <limits>
#include <numeric>

module gldx;

namespace gldx {
namespace {

constexpr float kFitPadding = 0.002f;
constexpr float kMinHalfExtent = 0.0005f;
constexpr float kGeometryEps = 1e-7f;

bool Finite(const glm::vec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool Finite(const glm::mat4& m) {
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r)
            if (!std::isfinite(m[c][r])) return false;
    return true;
}

glm::vec3 UnitOr(const glm::vec3& v, const glm::vec3& fallback) {
    const float length = glm::length(v);
    return std::isfinite(length) && length > kGeometryEps ? v / length : fallback;
}

std::array<glm::vec3, 3> BoxAxes(const OrientedBox& box) {
    std::array<glm::vec3, 3> axes{
        UnitOr(box.axes[0], glm::vec3(1, 0, 0)),
        UnitOr(box.axes[1], glm::vec3(0, 1, 0)),
        UnitOr(box.axes[2], glm::vec3(0, 0, 1))};
    return axes;
}

// Jacobi's largest-diagonal rotation converges in a few sweeps and, unlike a
// power iteration, also finds the two thin sleeve directions.
std::array<glm::dvec3, 3> PrincipalAxes(const std::vector<glm::dvec3>& cloud,
                                      const glm::dvec3& mean) {
    glm::dmat3 covariance(0.0);
    for (const glm::dvec3& p : cloud) {
        const glm::dvec3 d = p - mean;
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 3; ++c)
                covariance[c][r] += d[r] * d[c];
    }
    glm::dmat3 vectors(1.0);
    for (int iteration = 0; iteration < 32; ++iteration) {
        int p = 0, q = 1;
        if (std::abs(covariance[0][2]) > std::abs(covariance[p][q])) { p = 0; q = 2; }
        if (std::abs(covariance[1][2]) > std::abs(covariance[p][q])) { p = 1; q = 2; }
        const double off = covariance[q][p];
        if (std::abs(off) <= 1e-14) break;
        const double tau = (covariance[q][q] - covariance[p][p]) / (2.0 * off);
        const double t = (tau >= 0.0 ? 1.0 : -1.0) / (std::abs(tau) + std::sqrt(1.0 + tau * tau));
        const double c = 1.0 / std::sqrt(1.0 + t * t);
        const double s = t * c;
        const double app = covariance[p][p], aqq = covariance[q][q];
        covariance[p][p] = app - t * off;
        covariance[q][q] = aqq + t * off;
        covariance[p][q] = covariance[q][p] = 0.0;
        for (int k = 0; k < 3; ++k) {
            if (k == p || k == q) continue;
            const double akp = covariance[k][p], akq = covariance[k][q];
            covariance[k][p] = covariance[p][k] = c * akp - s * akq;
            covariance[k][q] = covariance[q][k] = s * akp + c * akq;
            const double vkp = vectors[k][p], vkq = vectors[k][q];
            vectors[k][p] = c * vkp - s * vkq;
            vectors[k][q] = s * vkp + c * vkq;
        }
    }
    std::array<int, 3> order{0, 1, 2};
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
        return covariance[a][a] > covariance[b][b];
    });
    std::array<glm::dvec3, 3> result{};
    for (int i = 0; i < 3; ++i) {
        result[i] = glm::dvec3(vectors[0][order[i]], vectors[1][order[i]], vectors[2][order[i]]);
        if (!std::isfinite(glm::length(result[i])) || glm::length(result[i]) < 1e-12)
            result[i] = glm::dvec3(i == 0, i == 1, i == 2);
        result[i] = glm::normalize(result[i]);
        const int largest = std::abs(result[i][0]) >= std::abs(result[i][1])
                          && std::abs(result[i][0]) >= std::abs(result[i][2]) ? 0
                          : (std::abs(result[i][1]) >= std::abs(result[i][2]) ? 1 : 2);
        if (result[i][largest] < 0.0) result[i] = -result[i];
    }
    if (glm::dot(glm::cross(result[0], result[1]), result[2]) < 0.0) result[2] = -result[2];
    return result;
}

glm::vec3 Joint(const std::vector<glm::mat4>& world, int bone) {
    if (bone < 0 || static_cast<std::size_t>(bone) >= world.size() || !Finite(world[bone]))
        return glm::vec3(std::numeric_limits<float>::quiet_NaN());
    return glm::vec3(world[bone][3]);
}

bool FiniteJoint(const glm::vec3& p) { return Finite(p); }

void AddCapsule(ClothProxySet& out, const glm::vec3& a, const glm::vec3& b, float radius) {
    if (!FiniteJoint(a) || !FiniteJoint(b) || !std::isfinite(radius) || radius <= 0.0f) return;
    Capsule capsule;
    capsule.a = a;
    capsule.b = b;
    capsule.radius = radius;
    out.capsules.push_back(capsule);
}

void AddBox(ClothProxySet& out, const glm::vec3& center, const std::array<glm::vec3, 3>& axes,
            const glm::vec3& halfExtents, const glm::mat4& boneMatrix, int bone) {
    if (!FiniteJoint(center) || !Finite(boneMatrix)) return;
    OrientedBox box;
    box.center = center;
    box.axes[0] = UnitOr(axes[0], glm::vec3(1, 0, 0));
    box.axes[1] = UnitOr(axes[1], glm::vec3(0, 1, 0));
    box.axes[2] = UnitOr(axes[2], glm::vec3(0, 0, 1));
    box.halfExtents = halfExtents;
    box.boneMatrix = boneMatrix;
    box.bone = bone;
    out.boxes.push_back(box);
}

}  // namespace

ProxyFitResult FitSleeveProxy(const std::vector<SkinnedVertex>& vertices,
                              const std::vector<std::uint32_t>& indices, int bone,
                              const glm::mat4& restWorld, const glm::mat4& posedWorld,
                              float unitScale) {
    ProxyFitResult result;
    if (bone < 0 || vertices.empty() || !Finite(restWorld) || !Finite(posedWorld) ||
        !std::isfinite(unitScale) || unitScale <= 0.0f) {
        result.warning = "sleeve proxy: missing bone/vertices or invalid transform/units";
        return result;
    }
    const glm::mat4 localToPosed = glm::inverse(restWorld) * posedWorld;
    if (!Finite(localToPosed)) {
        result.warning = "sleeve proxy: singular rest transform";
        return result;
    }
    std::vector<glm::dvec3> cloud;
    cloud.reserve(indices.empty() ? vertices.size() : indices.size());
    std::vector<bool> used(vertices.size(), false);
    auto addVertex = [&](std::uint32_t index) {
        if (index >= vertices.size() || used[index] || !Finite(vertices[index].position)) return;
        used[index] = true;
        // Scale only the bind-space point: posedWorld's translation is already
        // the bone's metre-space origin and must not shrink with the asset units.
        const glm::vec3 posed = glm::vec3(localToPosed * glm::vec4(vertices[index].position * unitScale, 1.0f));
        if (Finite(posed)) cloud.emplace_back(posed);
    };
    if (indices.empty()) {
        for (std::uint32_t i = 0; i < vertices.size(); ++i) addVertex(i);
    } else {
        for (std::uint32_t index : indices) addVertex(index);
    }
    result.vertexCount = cloud.size();
    if (cloud.empty()) {
        result.warning = "sleeve proxy: no finite referenced vertices";
        return result;
    }
    glm::dvec3 mean(0.0);
    for (const glm::dvec3& p : cloud) mean += p;
    mean /= static_cast<double>(cloud.size());
    const auto principal = PrincipalAxes(cloud, mean);
    glm::dvec3 low(std::numeric_limits<double>::infinity()), high(-low);
    for (const glm::dvec3& p : cloud) {
        for (int i = 0; i < 3; ++i) {
            const double d = glm::dot(p - mean, principal[i]);
            low[i] = std::min(low[i], d);
            high[i] = std::max(high[i], d);
        }
    }
    OrientedBox box;
    box.center = glm::vec3(mean);
    for (int i = 0; i < 3; ++i) {
        box.axes[i] = glm::vec3(principal[i]);
        box.halfExtents[i] = static_cast<float>(std::max((high[i] - low[i]) * 0.5 + kFitPadding,
                                                       static_cast<double>(kMinHalfExtent)));
    }
    box.boneMatrix = posedWorld;
    box.bone = bone;
    result.proxies.boxes.push_back(box);
    if (result.vertexCount < 2 || !(box.halfExtents.x > 2.0f * kFitPadding + kGeometryEps)) {
        result.warning = "sleeve proxy: degenerate cloud; box only";
        return result;
    }
    const float length = 2.0f * box.halfExtents.x;
    const float radius = std::max(box.halfExtents.y, box.halfExtents.z);
    const int segments = length > 6.0f * radius ? 3 : 2;
    const float inset = std::min(radius, length * 0.25f);
    const float span = length - 2.0f * inset;
    for (int i = 0; i < segments; ++i) {
        const float t0 = static_cast<float>(i) / segments;
        const float t1 = static_cast<float>(i + 1) / segments;
        AddCapsule(result.proxies,
                   box.center + box.axes[0] * (-inset + span * t0),
                   box.center + box.axes[0] * (-inset + span * t1), radius);
    }
    return result;
}

ClothProxySet BuildBodyProxySet(const Skeleton& skeleton, const RigProfile& rig,
                                const std::vector<glm::mat4>& world) {
    ClothProxySet out;
    if (skeleton.empty() || world.empty()) return out;
    const glm::vec3 hips = Joint(world, rig.hips);
    const glm::vec3 head = Joint(world, rig.head);
    const glm::vec3 spine = FiniteJoint(Joint(world, rig.spine)) ? Joint(world, rig.spine) : hips;
    const glm::vec3 chest = FiniteJoint(Joint(world, rig.chest)) ? Joint(world, rig.chest) : head;
    if (!FiniteJoint(hips) && !FiniteJoint(spine) && !FiniteJoint(chest) && !FiniteJoint(head)) return out;
    const float scaleReference = FiniteJoint(head) && FiniteJoint(hips) ? glm::length(head - hips)
                             : (FiniteJoint(chest) && FiniteJoint(hips) ? glm::length(chest - hips) : 0.7f);
    const float scale = std::clamp(scaleReference, 0.2f, 2.5f);
    std::array<glm::vec3, 3> axes{
        UnitOr(rig.side, glm::vec3(1, 0, 0)),
        UnitOr(rig.up, glm::vec3(0, 1, 0)),
        UnitOr(rig.forward, glm::vec3(0, 0, 1))};
    axes[2] = UnitOr(glm::cross(axes[0], axes[1]), axes[2]);
    axes[1] = UnitOr(glm::cross(axes[2], axes[0]), axes[1]);
    const int torsoBone = rig.chest >= 0 ? rig.chest : (rig.spine >= 0 ? rig.spine : rig.hips);
    if (FiniteJoint(chest) && FiniteJoint(spine)) {
        const glm::vec3 center = (chest + spine) * 0.5f;
        const float halfHeight = std::max(glm::length(chest - spine) * 0.5f + 0.06f * scale, 0.05f);
        glm::vec3 halfExtents(0.16f * scale, halfHeight, 0.10f * scale);
        const glm::vec3 leftHip = Joint(world, rig.legUp[kRigLeft]);
        const glm::vec3 rightHip = Joint(world, rig.legUp[kRigRight]);
        if (FiniteJoint(leftHip) && FiniteJoint(rightHip))
            halfExtents.x = std::max(glm::length(leftHip - rightHip) * 0.65f, 0.03f);
        AddBox(out, center, axes, halfExtents,
               torsoBone >= 0 && static_cast<std::size_t>(torsoBone) < world.size() ? world[torsoBone] : glm::mat4(1),
               torsoBone);
    }
    if (FiniteJoint(hips)) {
        glm::vec3 halfExtents(0.17f * scale, 0.10f * scale, 0.11f * scale);
        const glm::vec3 leftHip = Joint(world, rig.legUp[kRigLeft]);
        const glm::vec3 rightHip = Joint(world, rig.legUp[kRigRight]);
        if (FiniteJoint(leftHip) && FiniteJoint(rightHip))
            halfExtents.x = std::max(glm::length(leftHip - rightHip) * 0.7f, 0.03f);
        AddBox(out, hips - axes[1] * 0.04f * scale, axes, halfExtents,
               rig.hips >= 0 && static_cast<std::size_t>(rig.hips) < world.size() ? world[rig.hips] : glm::mat4(1),
               rig.hips);
    }
    auto limb = [&](int a, int b, float fraction, float minimum, float maximum) {
        const glm::vec3 from = Joint(world, a), to = Joint(world, b);
        if (!FiniteJoint(from) || !FiniteJoint(to) || !(glm::length(to - from) > kGeometryEps)) return;
        AddCapsule(out, from, to, std::clamp(glm::length(to - from) * fraction, minimum * scale, maximum * scale));
    };
    for (int side = 0; side < kRigSides; ++side) {
        const glm::vec3 hip = Joint(world, rig.legUp[side]);
        const glm::vec3 knee = Joint(world, rig.legLow[side]);
        if (FiniteJoint(hip) && FiniteJoint(knee) && glm::length(knee - hip) > kGeometryEps) {
            AddCapsule(out, glm::mix(hip, knee, 0.22f), knee,
                       std::clamp(glm::length(knee - hip) * 0.24f, 0.05f * scale, 0.10f * scale));
        }
        limb(rig.legLow[side], rig.foot[side], 0.20f, 0.035f, 0.075f);
        limb(rig.armUp[side], rig.armLow[side], 0.24f, 0.035f, 0.065f);
        limb(rig.armLow[side], rig.hand[side], 0.20f, 0.025f, 0.055f);
    }
    return out;
}

ClothProxySet TransformProxySet(const ClothProxySet& source, const glm::mat4& delta) {
    ClothProxySet out = source;
    if (!Finite(delta)) return out;
    const glm::mat3 linear(delta);
    const std::array<float, 3> scales{
        glm::length(linear[0]), glm::length(linear[1]), glm::length(linear[2])};
    for (Capsule& capsule : out.capsules) {
        if (!Finite(capsule.a) || !Finite(capsule.b) || !std::isfinite(capsule.radius)) continue;
        capsule.a = glm::vec3(delta * glm::vec4(capsule.a, 1.0f));
        capsule.b = glm::vec3(delta * glm::vec4(capsule.b, 1.0f));
        capsule.radius *= std::max({scales[0], scales[1], scales[2]});
    }
    for (OrientedBox& box : out.boxes) {
        if (!Finite(box.center) || !Finite(box.boneMatrix)) continue;
        box.center = glm::vec3(delta * glm::vec4(box.center, 1.0f));
        for (int i = 0; i < 3; ++i) {
            const glm::vec3 axis = linear * box.axes[i];
            const float length = glm::length(axis);
            box.axes[i] = length > kGeometryEps ? axis / length : box.axes[i];
            box.halfExtents[i] *= std::isfinite(scales[i]) ? scales[i] : 1.0f;
        }
        box.boneMatrix = delta * box.boneMatrix;
    }
    return out;
}

glm::vec3 ClosestPointOnObb(const glm::vec3& p, const OrientedBox& box) noexcept {
    if (!Finite(p) || !Finite(box.center)) return glm::vec3(0.0f);
    const auto axes = BoxAxes(box);
    const glm::vec3 d = p - box.center;
    glm::vec3 closest = box.center;
    for (int i = 0; i < 3; ++i) {
        const float half = std::isfinite(box.halfExtents[i]) ? std::max(box.halfExtents[i], 0.0f) : 0.0f;
        closest += axes[i] * std::clamp(glm::dot(d, axes[i]), -half, half);
    }
    return closest;
}

float SignedDistanceToObb(const glm::vec3& p, const OrientedBox& box) noexcept {
    if (!Finite(p) || !Finite(box.center)) return 0.0f;
    const auto axes = BoxAxes(box);
    const glm::vec3 d = p - box.center;
    glm::vec3 q(0.0f);
    for (int i = 0; i < 3; ++i) {
        const float half = std::isfinite(box.halfExtents[i]) ? std::max(box.halfExtents[i], 0.0f) : 0.0f;
        q[i] = std::abs(glm::dot(d, axes[i])) - half;
    }
    const float outside = glm::length(glm::max(q, glm::vec3(0.0f)));
    return outside + std::min(std::max(q.x, std::max(q.y, q.z)), 0.0f);
}

ClothPenetrationStats MeasureTrianglePenetration(const std::vector<glm::vec3>& vertices,
                                                 const std::vector<std::uint32_t>& triangles,
                                                 const ClothProxySet& proxies, float clothThickness) {
    ClothPenetrationStats out;
    if (!std::isfinite(clothThickness) || clothThickness < 0.0f) return out;
    std::vector<float> depths;
    int validTriangles = 0;
    for (std::size_t i = 0; i + 2 < triangles.size(); i += 3) {
        const std::uint32_t ids[3]{triangles[i], triangles[i + 1], triangles[i + 2]};
        if (ids[0] >= vertices.size() || ids[1] >= vertices.size() || ids[2] >= vertices.size()) continue;
        const glm::vec3& a = vertices[ids[0]];
        const glm::vec3& b = vertices[ids[1]];
        const glm::vec3& c = vertices[ids[2]];
        if (!Finite(a) || !Finite(b) || !Finite(c)) continue;
        const glm::vec3 cross = glm::cross(b - a, c - a);
        if (!Finite(cross) || !(glm::length(cross) > kGeometryEps)) continue;
        ++validTriangles;
        const std::array<glm::vec3, 4> samples{
            (a + b + c) / 3.0f, (a + b) * 0.5f, (b + c) * 0.5f, (c + a) * 0.5f};
        bool contact = false;
        for (const glm::vec3& p : samples) {
            float deepest = 0.0f;
            for (const Capsule& capsule : proxies.capsules) {
                if (!Finite(capsule.a) || !Finite(capsule.b) || !std::isfinite(capsule.radius)) continue;
                const float reach = std::max(capsule.radius, 0.0f) + clothThickness;
                if (reach <= 0.0f) continue;
                const float distance = glm::length(p - ClosestPointOnSegment(capsule.a, capsule.b, p));
                deepest = std::max(deepest, reach - distance);
            }
            for (const OrientedBox& box : proxies.boxes) deepest = std::max(deepest, -SignedDistanceToObb(p, box) + clothThickness);
            if (std::isfinite(deepest) && deepest > 0.0f) {
                depths.push_back(deepest);
                out.maxDepth = std::max(out.maxDepth, deepest);
                contact = true;
            }
        }
        if (contact) ++out.triangleContacts;
    }
    if (!depths.empty()) {
        std::sort(depths.begin(), depths.end());
        const std::size_t rank = (depths.size() * 95 + 99) / 100;
        out.p95Depth = depths[std::min(rank, depths.size()) - 1];
    }
    if (validTriangles > 0) out.unresolved = static_cast<float>(out.triangleContacts) / validTriangles;
    return out;
}

std::string ClothProxySelfTest() {
    std::string fail;
    auto add = [&](const char* what, bool ok) { if (!ok) { fail += what; fail += '\n'; } };
    auto near = [](float a, float b) { return std::isfinite(a) && std::abs(a - b) < 1e-5f; };
    auto nearVec = [&](const glm::vec3& a, const glm::vec3& b) { return glm::length(a - b) < 1e-5f; };
    OrientedBox box;
    box.halfExtents = glm::vec3(1, 2, 3);
    add("obb: inside", near(SignedDistanceToObb(glm::vec3(0), box), -1));
    add("obb: on face", near(SignedDistanceToObb(glm::vec3(1, 0, 0), box), 0));
    add("obb: outside face", near(SignedDistanceToObb(glm::vec3(1.5f, 0, 0), box), 0.5f));
    add("obb: outside corner", near(SignedDistanceToObb(glm::vec3(2, 3, 4), box), std::sqrt(3.0f)));
    add("obb: closest", nearVec(ClosestPointOnObb(glm::vec3(2, 4, 5), box), glm::vec3(1, 2, 3)));
    add("obb: closest inside", nearVec(ClosestPointOnObb(glm::vec3(0.2f, 0, 0), box), glm::vec3(0.2f, 0, 0)));
    ClothProxySet capsules;
    Capsule cap;
    cap.a = glm::vec3(-1, 0, 0); cap.b = glm::vec3(1, 0, 0); cap.radius = 0.1f;
    capsules.capsules.push_back(cap);
    const std::vector<glm::vec3> triangle{glm::vec3(-0.2f, -0.05f, 0), glm::vec3(0.2f, -0.05f, 0), glm::vec3(0, 0.05f, 0)};
    const ClothPenetrationStats stats = MeasureTrianglePenetration(triangle, {0, 1, 2}, capsules, 0);
    add("triangles: contacts", stats.triangleContacts == 1);
    add("triangles: depth", near(stats.maxDepth, 0.1f) && near(stats.p95Depth, 0.1f));
    add("triangles: unresolved", near(stats.unresolved, 1));
    add("triangles: degenerate", MeasureTrianglePenetration(std::vector<glm::vec3>(3), {0, 1, 2}, capsules).triangleContacts == 0);
    add("triangles: invalid", MeasureTrianglePenetration(triangle, {0, 1, 99}, capsules).triangleContacts == 0);
    ClothProxySet boxes;
    boxes.boxes.push_back(box);
    add("triangles: box depth", near(MeasureTrianglePenetration({glm::vec3(0.5f), glm::vec3(0.6f, 0.5f, 0.5f), glm::vec3(0.4f)}, {0, 1, 2}, boxes, 0).maxDepth, 0.55f));
    const ClothProxySet transformed = TransformProxySet(boxes, glm::scale(glm::mat4(1), glm::vec3(2, 3, 4)));
    for (const glm::vec3& axis : transformed.boxes[0].axes) add("transform: normalized axis", near(glm::length(axis), 1));
    add("transform: extents", nearVec(transformed.boxes[0].halfExtents, glm::vec3(2, 6, 12)));
    std::vector<SkinnedVertex> cloud;
    std::vector<std::uint32_t> indices;
    for (int i = 0; i < 24; ++i) {
        SkinnedVertex vertex;
        vertex.position = glm::vec3(100.0f * i / 23.0f, std::sin(i * 0.7f) * 3, std::cos(i * 0.9f) * 2);
        cloud.push_back(vertex);
        indices.push_back(static_cast<std::uint32_t>(i));
    }
    const glm::mat4 posed = glm::translate(glm::mat4(1), glm::vec3(5, 6, 7));
    const ProxyFitResult fit = FitSleeveProxy(cloud, indices, 2, glm::mat4(1), posed, 0.01f);
    add("fit: warning", fit.warning.empty());
    add("fit: vertex count", fit.vertexCount == cloud.size());
    add("fit: finite nonempty", fit.proxies.boxes.size() == 1 && !fit.proxies.capsules.empty() &&
        Finite(fit.proxies.boxes[0].center) && Finite(fit.proxies.boxes[0].halfExtents));
    add("fit: principal extent", fit.proxies.boxes[0].halfExtents.x > fit.proxies.boxes[0].halfExtents.y &&
        fit.proxies.boxes[0].halfExtents.x > fit.proxies.boxes[0].halfExtents.z);
    add("fit: metres", near(fit.proxies.boxes[0].center.x, 5.5f) &&
        std::abs(fit.proxies.boxes[0].center.y - 6.0f) < 0.01f && std::abs(fit.proxies.boxes[0].center.z - 7.0f) < 0.01f);
    add("fit: bone", fit.proxies.boxes[0].bone == 2 && fit.proxies.boxes[0].boneMatrix == posed);
    add("fit: empty warning", !FitSleeveProxy({}, {}, 0, glm::mat4(1), glm::mat4(1), 1).warning.empty());
    return fail;
}

}  // namespace gldx
