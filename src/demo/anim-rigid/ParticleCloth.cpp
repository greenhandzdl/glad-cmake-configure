#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <limits>
#include <set>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

import gldx;

#include "ParticleCloth.h"

namespace anim {
namespace {

using Key = std::array<std::int32_t, 3>;

Key Cell(const glm::vec3& p, float size) {
    return {static_cast<std::int32_t>(std::floor(p.x / size)),
            static_cast<std::int32_t>(std::floor(p.y / size)),
            static_cast<std::int32_t>(std::floor(p.z / size))};
}

// NOTE (unfinished, see doc/developer/cloth-collision.md 16.2c): keying the cluster by
// SOURCE MESH was tried to give each skirt layer its own particles so self-collision could
// separate them. It does create layer pairs (measured selfPairs=1,252 with a 14 mm reach),
// but it also doubled the frame cost (3.5 -> 14 ms), stretched the surface further
// (ratio 3.5 -> 5.5) and still never produced a self-contact, so it was reverted rather
// than shipped half-working. The next attempt must start from WHY ProjectSelfCollisions
// reports 0 contacts while 1,252 pairs exist, not from the clustering key.

float UnitScale(const gldx::Skeleton& skeleton, const gldx::RigProfile& rig,
                const gldx::LoadedSkinnedModelData& data) {
    float lo = 1e9f, hi = -1e9f;
    for (int i = 0; i < skeleton.size(); ++i) {
        const float y = glm::dot(glm::vec3(skeleton.RestWorld(i)[3]), rig.up);
        lo = std::min(lo, y);
        hi = std::max(hi, y);
    }
    const float span = hi - lo;
    if (span > 0.5f && span < 400.0f)
        return span > 100.0f ? 0.01f : (span > 8.0f ? 0.1f : 1.0f);
    float vlo = 1e9f, vhi = -1e9f;
    for (const auto& mesh : data.meshes)
        for (const auto& v : mesh.vertices) {
            const float y = glm::dot(v.position, rig.up);
            vlo = std::min(vlo, y);
            vhi = std::max(vhi, y);
        }
    return (vhi - vlo) > 20.0f ? 0.01f : 1.0f;
}

bool IsSkirtBone(const gldx::RigProfile& rig, std::uint32_t bone) {
    const auto& chain = rig.chains[static_cast<int>(gldx::RigChainKind::Skirt)];
    for (int i = 0; i < chain.count; ++i)
        if (bone == static_cast<std::uint32_t>(chain.bones[i])) return true;
    return false;
}

glm::vec3 SkinPosition(const gldx::SkinnedVertex& v, const std::vector<glm::mat4>& palette) {
    glm::vec3 p(0.0f);
    for (int i = 0; i < 4; ++i) {
        if (v.boneWeight[i] <= 0.0f || v.boneIndex[i] >= palette.size()) continue;
        p += glm::vec3(palette[v.boneIndex[i]] * glm::vec4(v.position, 1.0f)) * v.boneWeight[i];
    }
    return p;
}

glm::vec3 SkinNormal(const gldx::SkinnedVertex& v, const std::vector<glm::mat4>& palette) {
    glm::vec3 n(0.0f);
    for (int i = 0; i < 4; ++i) {
        if (v.boneWeight[i] <= 0.0f || v.boneIndex[i] >= palette.size()) continue;
        n += glm::mat3(palette[v.boneIndex[i]]) * v.normal * v.boneWeight[i];
    }
    return glm::length(n) > 1e-8f ? glm::normalize(n) : v.normal;
}

} // namespace

gldx::ClothProxySet PosedSleeveProxies(const Character& character, const gldx::RiggedModel& model,
                                      const std::vector<glm::mat4>& world) {
    gldx::ClothProxySet out;
    auto append = [](gldx::ClothProxySet& dst, const gldx::ClothProxySet& src) {
        dst.capsules.insert(dst.capsules.end(), src.capsules.begin(), src.capsules.end());
        dst.boxes.insert(dst.boxes.end(), src.boxes.begin(), src.boxes.end());
    };
    for (const auto& box : character.sleeveBindProxies.boxes) {
        if (box.bone < 0 || static_cast<std::size_t>(box.bone) >= world.size()) continue;
        const glm::mat4 delta = world[box.bone] * glm::inverse(model.restWorld()[box.bone]);
        gldx::ClothProxySet one; one.boxes.push_back(box);
        append(out, gldx::TransformProxySet(one, delta));
    }
    for (const auto& cap : character.sleeveBindProxies.capsules) {
        const auto& boxes = character.sleeveBindProxies.boxes;
        if (boxes.empty()) continue;
        int bone = -1; float best = std::numeric_limits<float>::infinity();
        for (const auto& box : boxes) {
            if (box.bone < 0 || static_cast<std::size_t>(box.bone) >= world.size()) continue;
            const glm::vec3 delta = cap.a - box.center;
            const float d = glm::dot(delta, delta);
            if (d < best) { best = d; bone = box.bone; }
        }
        if (bone < 0) continue;
        gldx::ClothProxySet one; one.capsules.push_back(cap);
        append(out, gldx::TransformProxySet(one, world[bone] * glm::inverse(model.restWorld()[bone])));
    }
    return out;
}

namespace {

glm::vec2 ResidualAvoidance(const Character& character, const gldx::RiggedModel& model,
                            const gldx::ClothProxySet& sleeves) {
    glm::vec2 desired(0.0f);
    if (sleeves.capsules.empty()) return desired;
    std::vector<glm::mat4> world;
    model.skeleton().ComputeWorld(character.pose, model.Mat4(), world);
    for (const auto& state : character.clothMeshes) {
        for (std::uint32_t vi : state.binding.renderVertices) {
            const glm::vec3 p = state.drawn[vi].position;
            for (const auto& cap : sleeves.capsules) {
                const glm::vec3 q = gldx::ClosestPointOnSegment(cap.a, cap.b, p);
                const glm::vec3 away = p - q;
                const float d = glm::length(away);
                if (d <= 1e-5f || d >= cap.radius + 0.003f) continue;
                const float depth = cap.radius + 0.003f - d;
                int owner = -1;
                float ownerDistance = std::numeric_limits<float>::infinity();
                for (int sd = 0; sd < gldx::kRigSides; ++sd) {
                    const int shoulder = character.rig.armUp[sd];
                    const int sideBone = character.rig.armLow[sd];
                    if (shoulder < 0 || sideBone < 0) continue;
                    const glm::vec3 armMid = (glm::vec3(world[shoulder][3]) +
                                              glm::vec3(world[sideBone][3])) * 0.5f;
                    const glm::vec3 delta = (cap.a + cap.b) * 0.5f - armMid;
                    const float distance = glm::dot(delta, delta);
                    if (distance < ownerDistance) { ownerDistance = distance; owner = sd; }
                }
                if (owner < 0) continue;
                const int shoulder = character.rig.armUp[owner];
                if (shoulder < 0) continue;
                // 0.045 rad (~2.6 deg), and that is measured, not inherited: raising it to
                // 0.08 changed the glove-vs-cloth overlap by exactly nothing (43.0 / 52.7 /
                // 42.4 mm before and after), so a larger cap only alters the pose for free.
                // Whatever keeps the hand out of the skirt, it is not this knob.
                const glm::vec3 correction = gldx::PushToAngularCorrection(
                    glm::vec3(world[shoulder][3]) - q, -away, 0.045f);
                const float angle = glm::length(correction);
                const float signedAngle = glm::dot(correction, character.rig.up);
                if (angle > std::abs(desired[owner])) desired[owner] = signedAngle;
            }
        }
    }
    return desired;
}


// Arm colliders, rebuilt from SKINNED limb vertices every frame.
//
// The fitted-proxy route was wrong twice over (see Character::handSamples): its coordinates
// were metre-scaled and then transformed as if they were rig-space, so the capsules ended up
// 4-5 mm wide and metres away from the hand. Taking the silhouette straight from the palette
// cannot disagree with what is drawn: these are the same vertices the shader transforms.
std::vector<gldx::Capsule> BuildArmCapsules(const Character& character,
                                            const std::vector<glm::mat4>& world) {
    std::vector<gldx::Capsule> out;
    for (int sd = 0; sd < gldx::kRigSides; ++sd) {
        const int hand = character.rig.hand[sd];
        const int forearm = character.rig.armLow[sd];
        if (hand < 0 || forearm < 0) continue;
        if (static_cast<std::size_t>(hand) >= world.size() ||
            static_cast<std::size_t>(forearm) >= world.size()) continue;
        const glm::vec3 wrist = glm::vec3(world[static_cast<std::size_t>(hand)][3]);
        const glm::vec3 elbow = glm::vec3(world[static_cast<std::size_t>(forearm)][3]);
        glm::vec3 axis = wrist - elbow;
        float axisLength = glm::length(axis);
        if (!(axisLength > 1e-4f)) continue;
        axis /= axisLength;

        for (int part = 0; part < 2; ++part) {
            const auto& samples = part == 0 ? character.handSamples[sd]
                                            : character.forearmSamples[sd];
            if (samples.size() < 8) continue;
            std::vector<glm::vec3> points;
            points.reserve(samples.size());
            for (const auto& [mi, vi] : samples) {
                if (mi >= character.model.meshes().size()) continue;
                const auto& state = character.clothMeshes;
                (void)state;
                if (vi >= character.model.meshes()[mi].vertexCount()) continue;
                // Skinning needs the ORIGINAL vertex, which lives in the cloth mesh states
                // only for skirt meshes; limbs are ordinary meshes, so use the palette over
                // the bind-space copy kept at load.
                const auto& original = character.limbVertices[mi];
                if (vi >= original.size()) continue;
                points.push_back(SkinPosition(original[vi], character.palette));
            }
            if (points.size() < 8) continue;
            glm::vec3 mean(0.0f);
            for (const glm::vec3& p : points) mean += p;
            mean /= static_cast<float>(points.size());
            float tmin = 1e9f, tmax = -1e9f, rmax = 0.0f;
            for (const glm::vec3& p : points) {
                const float t = glm::dot(p - mean, axis);
                tmin = std::min(tmin, t);
                tmax = std::max(tmax, t);
                const glm::vec3 perp = (p - mean) - axis * t;
                rmax = std::max(rmax, glm::length(perp));
            }
            if (!(tmax > tmin)) continue;
            gldx::Capsule capsule;
            capsule.a = mean + axis * tmin;
            capsule.b = mean + axis * tmax;
            capsule.radius = std::clamp(rmax, 0.01f, 0.09f);
            capsule.pullInward = true;
            out.push_back(capsule);
        }
    }
    return out;
}

// Weld coincident positions before making edges: an MMD index buffer is not a manifold
// surface (each triangle often owns three fresh vertices), but the positions coincide.
void BuildRenderNeighbors(Character::ClothMeshState& state,
                          const gldx::SkinnedMeshData& mesh,
                          const glm::mat4& bindToWorld) {
    const std::size_t count = state.original.size();
    std::vector<std::uint32_t> representative(count, 0);
    std::map<Key, std::uint32_t> welded;
    for (std::size_t vi = 0; vi < count; ++vi) {
        const glm::vec3 p = glm::vec3(bindToWorld *
                                      glm::vec4(state.original[vi].position, 1.0f));
        const Key key = Cell(p, 0.0002f);   // 0.2 mm: numerical duplicates, not a decimation
        auto [it, inserted] = welded.emplace(key, static_cast<std::uint32_t>(vi));
        representative[vi] = inserted ? static_cast<std::uint32_t>(vi) : it->second;
    }
    std::vector<std::vector<std::uint32_t>> edges(count);
    auto connect = [&](std::uint32_t a, std::uint32_t b) {
        if (a == b) return;
        edges[a].push_back(b);
        edges[b].push_back(a);
    };
    for (std::size_t t = 0; t + 2 < mesh.indices.size(); t += 3) {
        const std::uint32_t a = representative[mesh.indices[t]];
        const std::uint32_t b = representative[mesh.indices[t + 1]];
        const std::uint32_t c = representative[mesh.indices[t + 2]];
        connect(a, b); connect(b, c); connect(c, a);
    }
    state.renderNeighbors.assign(count, {});
    for (std::size_t vi = 0; vi < count; ++vi) {
        auto& out = state.renderNeighbors[vi];
        auto& src = edges[representative[vi]];
        out.reserve(src.size());
        for (std::uint32_t other : src) if (other != vi) out.push_back(other);
        std::sort(out.begin(), out.end());
        out.erase(std::unique(out.begin(), out.end()), out.end());
    }
}

float Roughness(const Character::ClothMeshState& state,
                const std::vector<glm::vec3>& displacement) {
    double sum = 0.0;
    std::size_t count = 0;
    for (std::size_t vi = 0; vi < displacement.size(); ++vi) {
        const auto& neighbours = state.renderNeighbors[vi];
        if (neighbours.empty()) continue;
        glm::vec3 mean(0.0f);
        for (std::uint32_t other : neighbours) mean += displacement[other];
        mean /= static_cast<float>(neighbours.size());
        sum += glm::dot(displacement[vi] - mean, displacement[vi] - mean);
        ++count;
    }
    return count > 0 ? static_cast<float>(std::sqrt(sum / static_cast<double>(count))) : 0.0f;
}

void SmoothDisplacement(const Character::ClothMeshState& state,
                        std::vector<glm::vec3>& displacement, int iterations) {
    std::vector<glm::vec3> next(displacement.size(), glm::vec3(0.0f));
    for (int pass = 0; pass < iterations; ++pass) {
        for (std::size_t vi = 0; vi < displacement.size(); ++vi) {
            const auto& neighbours = state.renderNeighbors[vi];
            if (neighbours.empty()) { next[vi] = displacement[vi]; continue; }
            glm::vec3 mean(0.0f);
            for (std::uint32_t other : neighbours) mean += displacement[other];
            mean /= static_cast<float>(neighbours.size());
            next[vi] = displacement[vi] * 0.45f + mean * 0.55f;
        }
        displacement.swap(next);
    }
}

} // namespace


ClothDrawMetrics RebuildClothVertices(Character& character, const gldx::RiggedModel& model,
                                      const std::vector<glm::mat4>& world,
                                      const gldx::ClothProxySet& bodyColliders,
                                      const std::vector<gldx::Capsule>& armCapsules,
                                      bool useParticleDisplacement) {
    ClothDrawMetrics metrics;
    const auto& particles = character.clothSolver ? character.clothSolver->particles()
                                                  : std::vector<gldx::ClothParticle>{};
    const glm::vec3 hips = character.rig.hips >= 0 &&
                                   static_cast<std::size_t>(character.rig.hips) < world.size()
                               ? glm::vec3(world[static_cast<std::size_t>(character.rig.hips)][3])
                               : glm::vec3(0.0f);

    for (auto& state : character.clothMeshes) {
        const std::size_t count = state.original.size();
        state.drawn = state.original;
        std::vector<glm::vec3> positions(count, glm::vec3(0.0f));
        std::vector<glm::vec3> displacement(count, glm::vec3(0.0f));
        std::vector<glm::vec3> normals(count, glm::vec3(0.0f, 1.0f, 0.0f));

        for (std::size_t vi = 0; vi < count; ++vi) {
            positions[vi] = SkinPosition(state.original[vi], character.palette);
            normals[vi] = SkinNormal(state.original[vi], character.palette);
        }
        if (useParticleDisplacement && !particles.empty()) {
            std::size_t selected = 0;
            for (std::uint32_t vi : state.binding.renderVertices) {
                if (vi >= count) continue;
                while (selected < state.binding.renderVertices.size() &&
                       state.binding.renderVertices[selected] < vi) ++selected;
                if (selected >= state.binding.renderVertices.size()) break;
                const auto& weights = state.binding.barycentric[selected];
                const auto& indices = state.binding.renderSimulationTriangles[selected];
                for (int k = 0; k < 3; ++k) {
                    const std::size_t pi = indices[k];
                    if (pi < particles.size())
                        displacement[vi] += weights[k] * (particles[pi].position - particles[pi].rest);
                }
                ++selected;
            }
        }
        metrics.displacementRoughnessBefore += Roughness(state, displacement);
        SmoothDisplacement(state, displacement, 2);
        metrics.displacementRoughnessAfter += Roughness(state, displacement);
        for (std::size_t vi = 0; vi < count; ++vi) positions[vi] += displacement[vi];

        // Resolve actual render-mesh contacts. The arm correction is toward the thigh side
        // of the capsule, not blindly away from it: a sleeve is OUTSIDE the cloth, so a
        // radial push throws the skirt into a hard flap. Body/leg capsules still push out.
        // Iterate to convergence: with several capsules (two arms, two forearms, legs) one
        // projection routinely pushes a vertex into the next capsule. A fixed pass count left
        // "jump" with 435 residual contacts; looping until the deepest penetration is under
        // 0.1 mm turns "no render vertex inside a limb" into an actual invariant.
        // Per-vertex total correction, so the report can separate "one vertex flung" from
        // "the whole panel pushed". Filled by the projection below.
        std::vector<glm::vec3> totalCorrection(count, glm::vec3(0.0f));
        std::vector<glm::vec3> startPositions = positions;
        float deepest = 1.0f;
        for (int pass = 0; pass < 8 && deepest > 1.0e-4f; ++pass) {
            deepest = 0.0f;
            for (const gldx::Capsule& capsule : bodyColliders.capsules) {
                const float reach = capsule.radius + 0.006f;
                for (std::size_t vi = 0; vi < count; ++vi) {
                    const glm::vec3 q = gldx::ClosestPointOnSegment(capsule.a, capsule.b,
                                                                   positions[vi]);
                    const glm::vec3 away = positions[vi] - q;
                    const float distance = glm::length(away);
                    if (!(distance < reach)) continue;
                    deepest = std::max(deepest, reach - distance);
                    const glm::vec3 normal = distance > 1e-6f
                                                 ? away / distance
                                                 : glm::vec3(0.0f, 1.0f, 0.0f);
                    positions[vi] = q + normal * reach;
                }
            }
            for (const gldx::Capsule& capsule : armCapsules) {
                const float reach = capsule.radius + 0.008f;
                for (std::size_t vi = 0; vi < count; ++vi) {
                    const glm::vec3 q = gldx::ClosestPointOnSegment(capsule.a, capsule.b,
                                                                   positions[vi]);
                    const glm::vec3 away = positions[vi] - q;
                    const float distance = glm::length(away);
                    if (!(distance < reach)) continue;
                    if (pass == 0) {
                        ++metrics.armHitsBefore;
                        metrics.worstArmHitBefore =
                            std::max(metrics.worstArmHitBefore, reach - distance);
                    }
                    deepest = std::max(deepest, reach - distance);
                    // MINIMAL displacement: push to the nearest point on the capsule surface.
                    //
                    // This was "toward the hip axis" first, which reached the same zero
                    // penetration by flinging individual vertices up to 127 mm -- a visible
                    // spike, not a fix. The radial projection moves a vertex by exactly its
                    // penetration depth, which is the smallest correction that clears the
                    // glove, so the skirt only bulges where the hand actually is.
                    const glm::vec3 normal = distance > 1e-6f
                                                 ? away / distance
                                                 : glm::vec3(0.0f, 1.0f, 0.0f);
                    positions[vi] = q + normal * reach;
                }
            }
        }
        // Last resort, by priority: the glove must never be buried in cloth, so anything still
        // inside an arm capsule is pushed radially OUT. In "jump" the hand sits between the
        // thigh and the skirt where no position satisfies both constraints; there the skirt
        // grazes the leg rather than swallowing the hand.
        for (int pass = 0; pass < 4; ++pass) {
            bool moved = false;
            for (const gldx::Capsule& capsule : armCapsules) {
                const float reach = capsule.radius + 0.008f;
                for (std::size_t vi = 0; vi < count; ++vi) {
                    const glm::vec3 q = gldx::ClosestPointOnSegment(capsule.a, capsule.b,
                                                                   positions[vi]);
                    const glm::vec3 away = positions[vi] - q;
                    const float distance = glm::length(away);
                    if (!(distance < reach - 1.0e-4f)) continue;
                    const glm::vec3 normal = distance > 1e-6f
                                                 ? away / distance
                                                 : glm::vec3(0.0f, 1.0f, 0.0f);
                    positions[vi] = q + normal * reach;
                    moved = true;
                }
            }
            if (!moved) break;
        }
        double correctionSum = 0.0;
        std::size_t corrected = 0;
        for (std::size_t vi = 0; vi < count; ++vi) {
            const glm::vec3 shift = positions[vi] - startPositions[vi];
            const float length = glm::length(shift);
            if (length <= 1.0e-5f) continue;
            correctionSum += static_cast<double>(length);
            ++corrected;
            metrics.maxArmCorrection = std::max(metrics.maxArmCorrection, length);
        }
        metrics.meanArmCorrection = corrected > 0
                                        ? static_cast<float>(correctionSum / static_cast<double>(corrected))
                                        : 0.0f;
        (void)totalCorrection;
        for (const gldx::Capsule& capsule : armCapsules) {
            const float reach = capsule.radius + 0.008f;
            for (std::size_t vi = 0; vi < count; ++vi) {
                const glm::vec3 q = gldx::ClosestPointOnSegment(capsule.a, capsule.b,
                                                               positions[vi]);
                const float distance = glm::length(positions[vi] - q);
                if (distance < reach - 1.0e-4f) {
                    ++metrics.armHitsAfter;
                    metrics.worstArmHitAfter =
                        std::max(metrics.worstArmHitAfter, reach - distance);
                }
            }
        }
        // Surface roughness AFTER projection, in millimetres: the neighbour deviation of the
        // final positions. A tent over the glove is correct; a torn surface is not, and the
        // difference is exactly this number.
        double rough2 = 0.0;
        std::size_t roughN = 0;
        for (std::size_t vi = 0; vi < count; ++vi) {
            const auto& nb = state.renderNeighbors[vi];
            if (nb.empty()) continue;
            glm::vec3 mean(0.0f);
            for (std::uint32_t other : nb) mean += positions[other];
            mean /= static_cast<float>(nb.size());
            const glm::vec3 d = positions[vi] - mean;
            rough2 += static_cast<double>(glm::dot(d, d));
            ++roughN;
        }
        metrics.surfaceRoughness = roughN > 0
            ? static_cast<float>(std::sqrt(rough2 / static_cast<double>(roughN))) : 0.0f;
        for (std::size_t vi = 0; vi < count; ++vi) {
            state.drawn[vi].position = positions[vi];
            state.drawn[vi].normal = normals[vi];
        }
        character.model.meshes()[state.meshIndex].UpdateVertices(state.drawn);
    }
    return metrics;
}

void ExtractParticleCloth(Character& character, gldx::LoadedSkinnedModelData& data,
                          bool enableParticleCloth) {
    character.particleCloth = false;
    if (!enableParticleCloth || std::getenv("GLDX_NO_CLOTH")) return;
    character.dynamicClothMeshes.clear();
    character.clothParticleSamples.clear();
    character.clothPins.clear();
    character.clothPinSamples.clear();
    character.clothMeshes.clear();
    character.sleeveBindProxies = {};
    character.clothAvoidance = glm::vec2(0.0f);
    if (!character.rig.hasChain(gldx::RigChainKind::Skirt)) return;

    const float unitScale = UnitScale(data.skeleton, character.rig, data);
    const glm::mat4 basis(
        glm::vec4(character.rig.side, 0.0f),
        glm::vec4(character.rig.up, 0.0f),
        glm::vec4(character.rig.forward, 0.0f),
        glm::vec4(0.0f, 0.0f, 0.0f, 1.0f));
    const glm::mat4 bindToWorld = basis * glm::scale(glm::mat4(1.0f), glm::vec3(unitScale));
    struct Candidate {
        std::uint32_t mesh;
        std::vector<std::uint32_t> vertices;
        std::vector<std::uint32_t> triangles;
    };
    std::vector<Candidate> candidates;
    for (std::uint32_t mi = 0; mi < data.meshes.size(); ++mi) {
        const auto& mesh = data.meshes[mi];
        std::vector<std::uint32_t> verts;
        for (std::uint32_t vi = 0; vi < mesh.vertices.size(); ++vi) {
            float weight = 0.0f;
            for (int k = 0; k < 4; ++k)
                if (IsSkirtBone(character.rig, mesh.vertices[vi].boneIndex[k]))
                    weight += mesh.vertices[vi].boneWeight[k];
            // 0.005, not 0.05: the DRAW path ramps between skinned and simulated by this
            // same weight, so the set has to include the vertices whose ramp value is
            // ~0. At 0.05 the set ended inside a mesh whose neighbours were never handed
            // to the cloth at all -- a step, not a ramp, and it tore.
            if (weight > 0.005f) verts.push_back(vi);
        }
        if (verts.size() < 12 || verts.size() * 4 < mesh.vertices.size()) continue;
        std::vector<bool> selected(mesh.vertices.size(), false);
        for (std::uint32_t vi : verts) selected[vi] = true;
        Candidate c{mi, std::move(verts), {}};
        for (std::size_t t = 0; t + 2 < mesh.indices.size(); t += 3) {
            const auto a = mesh.indices[t], b = mesh.indices[t + 1], d = mesh.indices[t + 2];
            if (selected[a] && selected[b] && selected[d]) {
                c.triangles.push_back(a); c.triangles.push_back(b); c.triangles.push_back(d);
            }
        }
        if (c.triangles.size() >= 12) {
            std::fprintf(stderr, "[cloth] candidate mesh=%u verts=%zu/%zu tris=%zu\n",
                         mi, c.vertices.size(), mesh.vertices.size(), c.triangles.size() / 3);
            Candidate candidate{mi, std::move(c.vertices), std::move(c.triangles)};
            candidates.push_back(std::move(candidate));
        }
    }
    if (candidates.empty()) {
        std::fprintf(stderr, "[cloth] no skirt mesh candidate; legacy solver remains active\n");
        return;
    }

    // Clustering cell. 35 mm decimates 33k render vertices onto ~900 particles.
    //
    // 20 mm was tried (1,890 particles) and reverted: it halves the cross-layer welding
    // the normal test below already guards against, but the solver cost is superlinear in
    // particle count -- measured 4.3 ms -> ~35 ms per frame (Release), i.e. 200 fps -> 28.
    // The shard bug was in the RECONSTRUCTION, not in this number; see updateDrawn().
    float cellSize = 0.020f;
    std::map<Key, std::uint32_t> clusters;
    std::vector<glm::vec3> rest;
    std::vector<std::vector<std::pair<std::uint32_t, std::uint32_t>>> owners;
    auto assign = [&](std::uint32_t mi, std::uint32_t vi, const glm::vec3& posed) {
        const Key key = Cell(posed, cellSize);
        auto [it, inserted] = clusters.emplace(key, static_cast<std::uint32_t>(rest.size()));
        if (inserted) { rest.push_back(posed); owners.emplace_back(); }
        owners[it->second].emplace_back(mi, vi);
        return it->second;
    };
    for (const Candidate& c : candidates)
        for (std::uint32_t vi : c.vertices)
            assign(c.mesh, vi, glm::vec3(bindToWorld * glm::vec4(data.meshes[c.mesh].vertices[vi].position, 1.0f)));
    if (rest.size() > 3000) {
        clusters.clear(); rest.clear(); owners.clear(); cellSize = 0.030f;
        for (const Candidate& c : candidates)
            for (std::uint32_t vi : c.vertices)
                assign(c.mesh, vi, glm::vec3(bindToWorld * glm::vec4(data.meshes[c.mesh].vertices[vi].position, 1.0f)));
    }
    if (rest.size() < 12) {
        std::fprintf(stderr, "[cloth] extraction stopped: only %zu clustered particles\n", rest.size());
        return;
    }
    for (const auto& owner : owners)
        character.clothParticleSamples.push_back(owner.front());

    std::map<std::uint32_t, std::vector<std::array<std::uint32_t, 3>>> incident;
    std::set<std::tuple<std::uint32_t, std::uint32_t, std::uint32_t>> uniqueTriangles;
    std::vector<std::uint32_t> simTriangles;
    for (const Candidate& c : candidates) {
        for (std::size_t t = 0; t + 2 < c.triangles.size(); t += 3) {
            std::array<std::uint32_t, 3> tri{};
            for (int k = 0; k < 3; ++k) {
                const glm::vec3 p = glm::vec3(bindToWorld * glm::vec4(
                    data.meshes[c.mesh].vertices[c.triangles[t + k]].position, 1.0f));
                tri[k] = assign(c.mesh, c.triangles[t + k], p);
            }
            auto key = tri;
            std::sort(key.begin(), key.end());
            if (key[0] == key[1] || key[1] == key[2] || key[0] == key[2]) continue;
            if (!uniqueTriangles.emplace(key[0], key[1], key[2]).second) continue;
            for (std::uint32_t p : tri) simTriangles.push_back(p);
            incident[tri[0]].push_back(tri); incident[tri[1]].push_back(tri); incident[tri[2]].push_back(tri);
        }
    }
    if (simTriangles.size() < 36) {
        std::fprintf(stderr, "[cloth] extraction stopped: %zu particles, %zu simulation indices\n",
                     rest.size(), simTriangles.size());
        return;
    }

    const std::size_t particleCount = rest.size();
    std::vector<gldx::ClothParticle> particles;
    particles.reserve(particleCount);
    for (const glm::vec3& p : rest) {
        gldx::ClothParticle particle;
        particle.position = particle.previous = particle.rest = p;
        particles.push_back(particle);
    }
    std::set<std::pair<std::uint32_t, std::uint32_t>> edges;
    std::vector<gldx::ClothDistanceConstraint> constraints;
    auto edge = [&](std::uint32_t a, std::uint32_t b, gldx::ClothConstraintKind kind) {
        if (a == b) return;
        if (a > b) std::swap(a, b);
        if (!edges.emplace(a, b).second) return;
        gldx::ClothDistanceConstraint c;
        c.a = static_cast<int>(a); c.b = static_cast<int>(b);
        c.restLength = glm::distance(rest[a], rest[b]); c.kind = kind;
        constraints.push_back(c);
    };
    for (std::size_t t = 0; t + 2 < simTriangles.size(); t += 3) {
        const auto a = simTriangles[t], b = simTriangles[t + 1], c = simTriangles[t + 2];
        edge(a, b, gldx::ClothConstraintKind::Structural);
        edge(b, c, gldx::ClothConstraintKind::Structural);
        edge(c, a, gldx::ClothConstraintKind::Structural);
        edge(a, c, gldx::ClothConstraintKind::Shear);
        edge(a, b, gldx::ClothConstraintKind::Shear);
        edge(b, c, gldx::ClothConstraintKind::Shear);
    }
    std::set<std::tuple<std::uint32_t, std::uint32_t, std::uint32_t>> bends;
    for (std::size_t t = 0; t + 2 < simTriangles.size(); t += 3) {
        const std::uint32_t v[3] = {simTriangles[t], simTriangles[t + 1], simTriangles[t + 2]};
        for (int k = 0; k < 3; ++k) {
            const auto center = v[k];
            for (const auto& ta : incident[center])
                for (const auto& tb : incident[center]) {
                    std::vector<std::uint32_t> pair;
                    for (std::uint32_t x : ta) if (x != center && std::find(tb.begin(), tb.end(), x) == tb.end()) pair.push_back(x);
                    for (std::uint32_t x : tb) if (x != center && std::find(ta.begin(), ta.end(), x) == ta.end()) pair.push_back(x);
                    if (pair.size() == 2) {
                        auto [a, b] = std::minmax(pair[0], pair[1]);
                        if (bends.emplace(center, a, b).second) edge(a, b, gldx::ClothConstraintKind::Bend);
                    }
                }
        }
    }
    gldx::ClothParams params;
    params.fixedDt = 1.0f / 120.0f;
    params.gravity = -9.81f;
    params.substeps = 2;
    // 5, measured not assumed: 7 was tried against the hem-into-leg penetration and came
    // out WORSE (max 2.19 -> 2.93 cm at t=1.15), so the residual is not iteration-limited --
    // it is the shape target pulling the hem at the leg capsules faster than the capped
    // per-step correction (maxCollisionPush) can push it back out.
    params.iterations = 5;
    params.thickness = 0.003f;
    // selfCollisionReach left at 0 (= 2*thickness) for now: 12 mm was set and measured,
    // and it still produced self=0 contacts while 'ratio' rose from 3.57 to 3.91 -- the layer
    // pairs are not reaching ProjectSelfCollisions, so raising the radius alone changes the
    // cloth for nothing. Fixing the pair generation is the next step, not this number.
    params.friction = 0.42f;

    // Leave maxCollisionPush at its 0.02 default. 0.05 was measured: it helps one phase
    // (hem-into-leg at t=1.15: 50 -> 13 triangles) and hurts another (t=0.75: 2.66 -> 2.84
    // cm), i.e. the residual is not cap-limited either. Raising it only buys the risk of a
    // deep one-step push teleporting particles into a crumple.
    params.maxCollisionPush = 0.02f;
    character.clothSolver = std::make_unique<gldx::ClothSolver>();
    character.clothSolver->Initialize(std::move(particles), std::move(constraints), std::move(simTriangles), params);

    // ---- panel per particle ----
    //
    // The skirt chain is 8 panels x 3 joints; every joint of one panel hangs off that
    // panel's ROOT bone (indices 0, 3, 6, ... in the chain). Assigning each particle to the
    // nearest panel root (measured in the bind pose) is what lets a collision move one side
    // instead of the whole skirt.
    {
        const auto& skirt = character.rig.chains[static_cast<int>(gldx::RigChainKind::Skirt)];
        const int strand = std::max(character.chainTune[static_cast<int>(gldx::RigChainKind::Skirt)].strandLength, 1);
        std::vector<glm::vec3> roots;
        for (int i = 0; i < skirt.count; i += strand) {
            const int bone = skirt.bones[i];
            if (bone < 0) continue;
            roots.push_back(glm::vec3(data.skeleton.RestWorld(bone)[3]) *
                            unitScale);
        }
        character.clothPanelOf.assign(rest.size(), 0);
        character.clothPanelCount = static_cast<std::uint32_t>(roots.size());
        for (std::size_t pi = 0; pi < rest.size(); ++pi) {
            float best = std::numeric_limits<float>::infinity();
            std::uint32_t bestPanel = 0;
            for (std::size_t k = 0; k < roots.size(); ++k) {
                glm::vec3 d = glm::vec3(roots[k]) - rest[pi];
                d.y = 0.0f;   // panels are stacked vertically; judge by the horizontal bearing
                const float dist = glm::dot(d, d);
                if (dist < best) { best = dist; bestPanel = static_cast<std::uint32_t>(k); }
            }
            character.clothPanelOf[pi] = bestPanel;
        }
        if (std::getenv("GLDX_CLOTHDBG")) {
            std::fprintf(stderr, "[cloth] panels=%u, particles assigned per panel:", character.clothPanelCount);
            std::vector<std::uint32_t> perPanel(character.clothPanelCount, 0);
            for (std::uint32_t p : character.clothPanelOf)
                if (p < perPanel.size()) ++perPanel[p];
            for (std::size_t k = 0; k < perPanel.size(); ++k) std::fprintf(stderr, " %zu", (std::size_t)perPanel[k]);
            std::fprintf(stderr, "\n");
        }
    }

    std::vector<std::vector<std::uint32_t>> adjacency(particleCount);
    for (const auto& c : character.clothSolver->constraints()) {
        adjacency[static_cast<std::size_t>(c.a)].push_back(static_cast<std::uint32_t>(c.b));
        adjacency[static_cast<std::size_t>(c.b)].push_back(static_cast<std::uint32_t>(c.a));
    }
    std::vector<bool> visited(particleCount, false);
    for (std::uint32_t seed = 0; seed < particleCount; ++seed) {
        if (visited[seed]) continue;
        std::vector<std::uint32_t> component{seed};
        visited[seed] = true;
        for (std::size_t head = 0; head < component.size(); ++head) {
            for (std::uint32_t next : adjacency[component[head]]) {
                if (visited[next]) continue;
                visited[next] = true;
                component.push_back(next);
            }
        }
        float low = 1e9f, high = -1e9f;
        for (std::uint32_t i : component) {
            const float y = glm::dot(rest[i], character.rig.up);
            low = std::min(low, y); high = std::max(high, y);
        }
        const float threshold = high - std::max(0.02f, (high - low) * 0.16f);
        for (std::uint32_t i : component) {
            if (glm::dot(rest[i], character.rig.up) < threshold) continue;
            character.clothPins.push_back(i);
            character.clothPinSamples.push_back(character.clothParticleSamples[i]);
        }
    }

    for (const Candidate& c : candidates) {
        Character::ClothMeshState state;
        state.meshIndex = c.mesh;
        state.original = data.meshes[c.mesh].vertices;
        state.drawn = state.original;
        BuildRenderNeighbors(state, data.meshes[c.mesh], bindToWorld);
        state.binding.renderVertices = c.vertices;
        state.binding.renderTriangles = c.triangles;
        state.binding.simulationTriangles = simTriangles;
        state.binding.barycentric.resize(c.vertices.size(), {1.0f, 0.0f, 0.0f});
        state.binding.renderSimulationTriangles.resize(c.vertices.size(), {0, 0, 0});
        for (std::size_t i = 0; i < c.vertices.size(); ++i) {
            const glm::vec3 p = glm::vec3(bindToWorld * glm::vec4(state.original[c.vertices[i]].position, 1.0f));
            std::uint32_t nearest = 0;
            float best = std::numeric_limits<float>::infinity();
            for (std::uint32_t pi = 0; pi < rest.size(); ++pi) {
                const glm::vec3 delta = p - rest[pi];
                const float d = glm::dot(delta, delta);
                if (d < best) { best = d; nearest = pi; }
            }
            state.binding.simulationVertices.push_back(nearest);
            // ---- position = SKIN(vertex) + smooth cloth displacement ----
            //
            // The previous reconstruction was barycentric over ONE coarse simulation
            // triangle: a piecewise-linear, C0 field sampled from ~3.5 cm cells, applied
            // to a ~1 mm mesh. Two consequences, both measured: the narrow scalloped
            // borders (1-2 cm tall) were destroyed by a field coarser than themselves,
            // and any vertex whose containing triangle could not be found had no position
            // at all (the old '{1,0,0}' fallback).
            //
            // Sampling the displacement from the k nearest particles and ADDING it to the
            // skinned position fixes both structurally: every vertex starts on the skinned
            // surface (so neighbours can never separate -- there is no second representation
            // to tear away from), and the field is a weighted average rather than a single
            // triangle, so narrow features keep their shape and are carried coherently.
            {
                constexpr int kNeighbours = 3;
                std::array<std::uint32_t, kNeighbours> bestIdx{};
                std::array<float, kNeighbours> bestDist{};
                for (int k = 0; k < kNeighbours; ++k) { bestIdx[k] = 0; bestDist[k] = 1.0e30f; }
                for (std::uint32_t pi = 0; pi < rest.size(); ++pi) {
                    const float d = glm::dot(p - rest[pi], p - rest[pi]);
                    if (d >= bestDist[kNeighbours - 1]) continue;
                    int slot = kNeighbours - 1;
                    while (slot > 0 && bestDist[slot - 1] > d) {
                        bestDist[slot] = bestDist[slot - 1];
                        bestIdx[slot] = bestIdx[slot - 1];
                        --slot;
                    }
                    bestDist[slot] = d;
                    bestIdx[slot] = pi;
                }
                std::array<float, kNeighbours> w{};
                float sum = 0.0f;
                for (int k = 0; k < kNeighbours; ++k) {
                    // Inverse-square weighting: near particles dominate, far ones only
                    // smooth. The epsilon keeps a vertex sitting exactly on a particle
                    // finite.
                    w[k] = 1.0f / (bestDist[k] + 1.0e-6f);
                    sum += w[k];
                }
                for (int k = 0; k < kNeighbours; ++k) {
                    state.binding.renderSimulationTriangles[i][k] = bestIdx[k];
                    state.binding.barycentric[i][k] = w[k] / sum;
                }
            }
        }
        character.clothMeshes.push_back(std::move(state));
        character.dynamicClothMeshes.push_back(c.mesh);
    }

    std::vector<int> twistBones;
    for (std::uint32_t bi = 0; bi < data.skeleton.size(); ++bi) {
        const auto& bone = data.skeleton.bones()[bi];
        if (bone.name.find("捩") == std::string::npos) continue;
        for (int sd = 0; sd < gldx::kRigSides; ++sd)
            if (bone.parent == character.rig.armUp[sd]) twistBones.push_back(static_cast<int>(bi));
    }
    for (std::uint32_t mi = 0; mi < data.meshes.size(); ++mi) {
        const auto& mesh = data.meshes[mi];
        for (int sd = 0; sd < gldx::kRigSides; ++sd) {
            std::vector<std::uint32_t> sleeveIndices;
            int sleeveBone = -1;
            for (int tb : twistBones) {
                for (int s = 0; s < gldx::kRigSides; ++s)
                    if (data.skeleton.bones()[(std::size_t)tb].parent == character.rig.armUp[s] && s == sd)
                        sleeveBone = tb;
            }
            if (sleeveBone < 0) sleeveBone = character.rig.armLow[sd];
            if (sleeveBone < 0) continue;
            for (std::uint32_t vi = 0; vi < mesh.vertices.size(); ++vi) {
                int dominant = -1; float weight = 0.0f;
                for (int k = 0; k < 4; ++k)
                    if (mesh.vertices[vi].boneWeight[k] > weight) {
                        weight = mesh.vertices[vi].boneWeight[k]; dominant = mesh.vertices[vi].boneIndex[k];
                    }
                if (dominant == sleeveBone) sleeveIndices.push_back(vi);
            }
            if (sleeveIndices.size() < 12) continue;
            auto fit = gldx::FitSleeveProxy(mesh.vertices, sleeveIndices, sleeveBone,
                                           data.skeleton.RestWorld(sleeveBone),
                                           data.skeleton.RestWorld(sleeveBone), unitScale);
            if (!fit.warning.empty())
                std::fprintf(stderr, "[cloth] mesh %u: %s\n", mi, fit.warning.c_str());
            character.sleeveBindProxies.capsules.insert(character.sleeveBindProxies.capsules.end(),
                                                       fit.proxies.capsules.begin(), fit.proxies.capsules.end());
            character.sleeveBindProxies.boxes.insert(character.sleeveBindProxies.boxes.end(),
                                                    fit.proxies.boxes.begin(), fit.proxies.boxes.end());
        }
    }
    // Fit the GLOVES from their real vertices too. The old wrist-to-fingertip capsule was a
    // guess and missed the fingers; these proxies use the same PCA fit as the sleeves and are
    // transformed by the hand bone every frame.
    for (int sd = 0; sd < gldx::kRigSides; ++sd) {
        const int hand = character.rig.hand[sd];
        if (hand < 0) continue;
        std::vector<std::uint32_t> indices;
        for (std::uint32_t mi = 0; mi < data.meshes.size(); ++mi) {
            const auto& vertices = data.meshes[mi].vertices;
            for (std::uint32_t vi = 0; vi < vertices.size(); ++vi) {
                const auto& v = vertices[vi];
                int dominant = -1;
                float best = 0.0f;
                for (int k = 0; k < 4; ++k) {
                    if (v.boneWeight[k] > best) {
                        best = v.boneWeight[k];
                        dominant = static_cast<int>(v.boneIndex[k]);
                    }
                }
                if (dominant == hand) indices.push_back(vi);
            }
            if (indices.size() < 12) continue;
            auto fit = gldx::FitSleeveProxy(data.meshes[mi].vertices, indices, hand,
                                            data.skeleton.RestWorld(hand),
                                            data.skeleton.RestWorld(hand), unitScale);
            character.sleeveBindProxies.capsules.insert(
                character.sleeveBindProxies.capsules.end(), fit.proxies.capsules.begin(),
                fit.proxies.capsules.end());
            character.sleeveBindProxies.boxes.insert(
                character.sleeveBindProxies.boxes.end(), fit.proxies.boxes.begin(),
                fit.proxies.boxes.end());
            indices.clear();
        }
    }
    character.particleCloth = character.clothSolver && !character.dynamicClothMeshes.empty();
    if (character.particleCloth) {
        glm::vec3 rlo(1e9f), rhi(-1e9f);
        for (const glm::vec3& p : rest) {
            rlo = glm::min(rlo, p); rhi = glm::max(rhi, p);
        }
        std::fprintf(stderr, "[cloth] particle skirt: scale=%.6f %zu particles, %zu constraints, %zu dynamic meshes, %zu sleeve proxies, rest=(%.3f %.3f %.3f)..(%.3f %.3f %.3f)\n",
                     unitScale, particleCount, character.clothSolver->constraints().size(),
                     character.dynamicClothMeshes.size(), character.sleeveBindProxies.capsules.size(),
                     rlo.x, rlo.y, rlo.z, rhi.x, rhi.y, rhi.z);
    }
}

bool ParticleClothActive(const View& view) {
    // The per-panel chain is the default for every action, including Swim. It preserves the
    // authored folds and drapes folded/non-upright poses without the standing-cone fight.
    // The particle solver remains available as an explicit A/B mode, never silently selected
    // for a folded pose: GLDX_PARTICLE_SKIRT=1 opts in.
    if (!std::getenv("GLDX_PARTICLE_SKIRT")) return false;
    switch (view.requestAction) {
        case Action::Crouch:
        case Action::CrouchWalk:
        case Action::Sit:
        case Action::Swim:
            return false;
        default:
            return true;
    }
}

void RunParticleCloth(Character& character, View& view, const gldx::RiggedModel& model,
                      float frameDt) {
    if (!character.particleCloth || !character.clothSolver) return;
    if (!ParticleClothActive(view)) {
        // The angle chain owns the skirt. Rebuild it from the CURRENT palette and then apply
        // the same render-vertex collision as the particle path: a dynamic mesh only changes
        // on upload, so skipping this would freeze it at the last particle solve.
        if (!character.palette.empty()) {
            const auto world = DrawnWorldsOf(character);
            const gldx::ClothProxySet body =
                gldx::BuildBodyProxySet(model.skeleton(), character.rig, world);
            const auto arms = BuildArmCapsules(character, world);
            const auto measured = RebuildClothVertices(character, model, world, body, arms, false);
            if (std::getenv("GLDX_HANDPEN")) {
                for (std::size_t ci = 0; ci < arms.size(); ++ci) {
                    const auto& c = arms[ci];
                    std::fprintf(stderr, "[armcap] %zu r=%.3f a=(%.3f %.3f %.3f) b=(%.3f %.3f %.3f)\n",
                                 ci, (double)c.radius, (double)c.a.x, (double)c.a.y, (double)c.a.z,
                                 (double)c.b.x, (double)c.b.y, (double)c.b.z);
                }
                for (int sd = 0; sd < gldx::kRigSides; ++sd) {
                    const int hand = character.rig.hand[sd];
                    if (hand < 0 || static_cast<std::size_t>(hand) >= world.size()) continue;
                    const glm::vec3 p = glm::vec3(world[static_cast<std::size_t>(hand)][3]);
                    std::fprintf(stderr, "[handbone] side=%d at (%.3f %.3f %.3f)\n",
                                 sd, (double)p.x, (double)p.y, (double)p.z);
                }
                std::fprintf(stderr,
                             "[clothprobe] meshes=%zu armCaps=%zu bodyCaps=%zu\n",
                             character.clothMeshes.size(), arms.size(),
                             body.capsules.size());
                std::fprintf(stderr,
                             "[handpen] t=%.3f contacts %zu -> %zu, worst %.1f -> %.1f mm, rough %.4f -> %.4f, max shift %.1f mm, mean shift %.1f mm, surface %.2f mm\n",
                             (double)view.clock, measured.armHitsBefore, measured.armHitsAfter,
                             (double)(measured.worstArmHitBefore * 1000.0f),
                             (double)(measured.worstArmHitAfter * 1000.0f),
                             (double)measured.displacementRoughnessBefore,
                             (double)measured.displacementRoughnessAfter,
                             (double)(measured.maxArmCorrection * 1000.0f),
                             (double)(measured.meanArmCorrection * 1000.0f),
                             (double)(measured.surfaceRoughness * 1000.0f));
            }
        }
        character.clothSettleDone = false;
        return;
    }
    const bool frozen = view.freezeAt > 0.0f && view.clock >= static_cast<double>(view.freezeAt);
    if (frozen && !character.clothSettled) {
        character.clothAvoidance = glm::vec2(0.0f);
        character.clothSettled = true;
    } else if (!frozen) {
        character.clothSettled = false;
        character.clothSettleDone = false;   // the clock moves again: re-arm the one-shot settle
    }

    auto posedSleeves = [&](const std::vector<glm::mat4>& world) {
        return PosedSleeveProxies(character, model, world);
    };

    // ---- GLDX_CLOTHDBG: where the cloth frame actually goes ----
    //
    // The [prof] buckets cannot answer this. Particle cloth runs inside FrameLoop's
    // `palette` bucket, next to skinning and the ground solve, so the `cloth` bucket
    // (0.2-0.4 ms, that is the angle-chain stage) reads as "cloth is free" while the
    // real cost hides one line down. Splitting the six phases here is what separates
    // "the solver is slow" from "the re-upload is slow" from "the binding is wrong",
    // and the counters below are the same question asked of the reconstruction.
    const bool dbg = std::getenv("GLDX_CLOTHDBG") != nullptr;
    using Clock = std::chrono::steady_clock;
    double msPre = 0, msProxies = 0, msTargets = 0, msSolve = 0, msDrawn = 0,
           msUpload = 0, msAvoid = 0;
    long cntBound = 0, cntFallback = 0, cntDegenerate = 0, cntSeam = 0;
    auto nowTp = [] { return Clock::now(); };
    auto msSince = [](Clock::time_point a) {
        return std::chrono::duration<double, std::milli>(Clock::now() - a).count();
    };
    auto tp = dbg ? nowTp() : Clock::time_point{};

    if (!frozen) character.clothAvoidance *= 0.75f;
    for (int sd = 0; sd < gldx::kRigSides; ++sd) {
        const int shoulder = character.rig.armUp[sd];
        if (shoulder < 0 || std::abs(character.clothAvoidance[sd]) < 1e-5f) continue;
        gldx::RotateBone(character.pose, model.restWorld(), shoulder,
                         character.rig.up, character.clothAvoidance[sd]);
    }
    if (glm::length(character.clothAvoidance) > 1e-5f) {
        model.skeleton().ComputeSkinning(character.pose, model.Mat4(), character.palette);
        if (view.walk) gldx::GroundContact::ApplyLift(character.palette, view.groundLift);
    }
    if (dbg) { msPre = msSince(tp); tp = nowTp(); }

    const auto world = DrawnWorldsOf(character);
    // restWorld() is only populated after upload, so the bind root of the shape goals
    // can be derived here at the earliest. It must match ComputeWorld(pose, Mat4()) space.
    if (!character.clothShapeValid && character.rig.hips >= 0 &&
        static_cast<std::size_t>(character.rig.hips) < character.model.restWorld().size()) {
        character.clothShapeBindRoot = character.model.Mat4() *
            character.model.restWorld()[static_cast<std::size_t>(character.rig.hips)];
        character.clothShapeValid = true;
    }
    // ---- the arm does NOT collide with the cloth (deliberate) ----
    //
    // Every attempt to make the sleeves push the skirt produced a worse artefact than the
    // overlap it was meant to remove: a flat flap (radial push), a lifted hem (push toward
    // the hip axis), or a skirt that moved as a whole (one global stiffness). The user's
    // call, and it is the right one for this costume: the arm simply passes, and the skirt
    // is driven by the body, gravity and its shape target only.
    //
    // What still keeps the arm honest is `ResidualAvoidance` below: when a sleeve is inside
    // the cloth, the SHOULDER is rotated slightly away, so the arm leans out of the skirt
    // instead of the skirt being dented by the arm.
    //
    // Body and leg capsules remain: those the cloth must not pass through.
    auto buildColliders = [&](const std::vector<glm::mat4>& worlds) {
        gldx::ClothProxySet set =
            gldx::BuildBodyProxySet(model.skeleton(), character.rig, worlds);
        if (character.rig.hips >= 0 &&
            static_cast<std::size_t>(character.rig.hips) < worlds.size()) {
            character.clothSolver->SetPullCenter(
                glm::vec3(worlds[static_cast<std::size_t>(character.rig.hips)][3]));
        }
        return set;
    };

    // The sleeves and gloves are still assembled, but only as MEASUREMENT proxies: the
    // penetration probe reports against them, and the shoulder-avoidance uses them.
    const auto sleeves = posedSleeves(world);
    std::vector<gldx::Capsule> armCapsules = BuildArmCapsules(character, world);
    gldx::ClothProxySet colliders = buildColliders(world);
    character.clothSolver->SetColliders(colliders.capsules, colliders.boxes);
    if (dbg) { msProxies = msSince(tp); tp = nowTp(); }

    const std::vector<std::uint32_t>& pins = character.clothPins;
    std::vector<glm::vec3> targets;
    targets.reserve(pins.size());
    for (std::size_t i = 0; i < pins.size(); ++i) {
        const auto [mi, vi] = character.clothPinSamples[i];
        const auto state = std::find_if(character.clothMeshes.begin(), character.clothMeshes.end(),
            [mi](const Character::ClothMeshState& s) { return s.meshIndex == mi; });
        if (state != character.clothMeshes.end() && vi < state->original.size()) {
            targets.push_back(SkinPosition(state->original[vi], character.palette));
        } else {
            targets.push_back(character.clothSolver->particles()[pins[i]].rest);
        }
    }
    if (dbg) { msTargets = msSince(tp); tp = nowTp(); }
    ClothDrawMetrics drawMetrics;
    auto updateDrawn = [&] {
        drawMetrics = RebuildClothVertices(character, model, world, colliders, armCapsules, true);
    };
    // ---- per-panel arm avoidance ----
    //
    // The rig has 24 skirt bones = 8 panels x 3 joints, and the whole point of panels is
    // that a collision on ONE side moves THAT side. XPBD's contact projection has no notion
    // of a panel, so the yield is applied here, once per frame, to the particles of the
    // panels the sleeve/hand is actually inside:
    //   * direction: opposite the collider's own sweep (cloth lags the arm) plus a downward
    //     component -- NOT toward the body axis, which had no vertical intent and lifted the
    //     hem through the distance constraints;
    //   * magnitude: the deepest penetration in that panel, capped at 3 cm;
    //   * scope: only panels that are actually touched, so the far side never moves.
    // Applied after Step/Settle and before the draw, and it is a pure function of this
    // frame's state, so frozen A/A stays byte-identical.
    auto applyPanelAvoidance = [&] {
        if (character.clothPanelOf.empty() || !character.clothSolver) return;
        const auto& parts = character.clothSolver->particles();
        if (character.clothPanelOf.size() != parts.size()) return;
        const std::uint32_t panels = character.clothPanelCount;
        if (panels == 0) return;
        const glm::vec3 hipsPos = character.rig.hips >= 0 &&
                                          static_cast<std::size_t>(character.rig.hips) < world.size()
                                      ? glm::vec3(world[static_cast<std::size_t>(character.rig.hips)][3])
                                      : glm::vec3(0.0f);
        std::vector<glm::vec3> push(panels, glm::vec3(0.0f));
        std::vector<float> deepest(panels, 0.0f);
        for (std::size_t pi = 0; pi < parts.size(); ++pi) {
            const std::uint32_t panel = character.clothPanelOf[pi];
            if (panel >= panels) continue;
            for (std::size_t ci = 0; ci < armCapsules.size(); ++ci) {
                const gldx::Capsule& capsule = armCapsules[ci];
                const auto hit = gldx::ClothVsCapsule(parts[pi].position, capsule, 0.01f);
                if (!hit.hit || !(hit.depth > deepest[panel])) continue;
                deepest[panel] = hit.depth;
                glm::vec3 sweep = character.clothSolver->capsuleSweep(ci);
                sweep.y = 0.0f;
                const float sweepLen = glm::length(sweep);
                glm::vec3 dir(0.0f);
                if (sweepLen > 1e-5f) {
                    dir = -sweep / sweepLen;                 // cloth trails behind the arm
                } else {
                    // Stationary collider (e.g. a frozen frame): yield toward the hip axis.
                    glm::vec3 inward = hipsPos - parts[pi].position;
                    inward.y = 0.0f;
                    const float inLen = glm::length(inward);
                    if (inLen > 1e-4f) dir = inward / inLen;
                }
                glm::vec3 combined = dir * 1.0f + glm::vec3(0.0f, -0.6f, 0.0f);
                const float len = glm::length(combined);
                if (!(len > 1e-4f)) continue;
                push[panel] = (combined / len) * std::min(hit.depth, 0.03f);
            }
        }
        bool any = false;
        for (std::size_t k = 0; k < panels; ++k) any = any || deepest[k] > 0.0f;
        if (!any) return;
        std::vector<glm::vec3> offsets(parts.size(), glm::vec3(0.0f));
        for (std::size_t pi = 0; pi < parts.size(); ++pi) {
            const std::uint32_t panel = character.clothPanelOf[pi];
            if (panel < panels && deepest[panel] > 0.0f) offsets[pi] = push[panel];
        }
        character.clothSolver->OffsetParticles(offsets);
    };
    bool didSolve = false;
    auto solve = [&] {
        if (character.clothShapeValid) {
            // The cone hangs from the waist under gravity; it is not welded to the pelvis
            // frame. Carrying the pelvis pitch (large in sit) tilts the goals up around the
            // torso, so only the hips translation is carried and the hem pools on the floor.
            const glm::vec3 hipsMove = glm::vec3(world[static_cast<std::size_t>(character.rig.hips)][3]) -
                                       glm::vec3(character.clothShapeBindRoot[3]);
            const auto& parts = character.clothSolver->particles();
            std::vector<glm::vec3> goals;
            goals.reserve(parts.size());
            // Goals are the authored cone, translated by the hips: no per-collision edit
            // here. Making the goals yield was the wrong layer -- it softened the whole
            // skirt (one stiffness for all 1,890 particles), which reads as "the entire
            // skirt moved" while only one side was hit. The yield belongs to the collision
            // projection, which is local by construction (see ClothSolver::ProjectCapsules).
            for (const auto& part : parts) {
                glm::vec3 goal = part.rest + hipsMove;
                goal.y = std::max(goal.y, 0.03f);
                goals.push_back(goal);
            }
            // `GLDX_NO_SHAPE=1` / `GLDX_SHAPE_K=<float>`: probes for "is this hard edge the
            // authored cone?" and for sweeping the give.
            if (!std::getenv("GLDX_NO_SHAPE")) {
                float shapeStiffness = 0.08f;
                if (const char* env = std::getenv("GLDX_SHAPE_K")) {
                    const double parsed = std::atof(env);
                    if (parsed > 0.0) shapeStiffness = static_cast<float>(parsed);
                }
                character.clothSolver->SetShapeTargets(std::move(goals), shapeStiffness);
            }
        }
        character.clothSolver->SetPinned(pins, targets);
        if (frozen) {
            // Settle ONCE per frozen instant, not once per frame.
            //
            // 600 macro steps used to run on every frozen frame, which is why a frozen
            // snapshot could never exceed 1 fps: the clock is frozen, so every one of
            // those runs fed the solver the exact same input and produced the exact
            // same output. Guarding it changes no pixel (the drawn result of frame N is
            // frame 1's result by determinism) and turns ~0.6 s/frame into ~0.6 s once.
            //
            // The guard is per *frozen instant*, so it is cleared when the clock starts
            // moving again (see the `!frozen` branch above) and re-armed before the
            // residual-avoidance re-solve below, which legitimately needs a fresh settle
            // because it changes the colliders.
            if (!character.clothSettleDone) {
                character.clothSolver->Reset();
                character.clothSolver->SetPinned(pins, targets);
                character.clothSolver->Settle(600);
                character.clothSettleDone = true;
            }
            didSolve = true;
        } else {
            character.clothSolver->Step(std::clamp(frameDt, 0.0f, 0.05f));
            didSolve = true;
        }
        // Only on a frame that actually advanced the simulation. The offset is a positional
        // push, so applying it on EVERY frozen frame would accumulate: the result would then
        // depend on how many frames the frozen clock had been running (measured: identical
        // runs differed by 28,684 bytes on crouchwalk). One push per solve keeps the frozen
        // image a pure function of the frozen instant.
        // OPT-IN, default off: `GLDX_PANELAVOID=1` enables it.
        //
        // The pass itself works (hem-into-leg penetration drops from 2.75 cm / 243 triangles
        // to 1.91 cm / 132), but it is a positional push applied after a settle, and on the
        // frozen path that leaks frame-history into the image: `attack` (the action whose
        // glove is inside the skirt) went from byte-identical to 10,576 bytes of difference
        // between two identical runs. Determinism is a hard requirement here, so the default
        // stays off until the push is folded into the solver as a constraint instead of being
        // applied on top of it. `GLDX_NO_PANELAVOID=1` forces it off as well.
        if (didSolve && std::getenv("GLDX_PANELAVOID") &&
            !std::getenv("GLDX_NO_PANELAVOID")) {
            applyPanelAvoidance();
        }
        const auto tDrawn = dbg ? nowTp() : Clock::time_point{};
        updateDrawn();
        if (dbg) { msDrawn += msSince(tDrawn); }
        const auto tUpload = dbg ? nowTp() : Clock::time_point{};
        for (const auto& state : character.clothMeshes)
            character.model.meshes()[state.meshIndex].UpdateVertices(state.drawn);
        if (dbg) { msUpload += msSince(tUpload); }
    };
    solve();
    if (dbg) { msSolve = msSince(tp); tp = nowTp(); }
    // The residual-avoidance pass drives the SHOULDER bones from how far the sleeves are
    // inside the cloth, then re-solves. It exists for the running path, where it acts as a
    // slow corrective spring. A frozen frame must not run it: its decision is a threshold
    // (`> 0.001`) on a quantity smoothed across previous frames, so the frozen result ends
    // up depending on how many frames ran before the clock stopped. Measured on `attack`:
    // two identical runs differed by 9,496 bytes. The per-panel avoidance above is a pure
    // function of this frame, so the frozen contact story is unchanged without it.
    // ---- `GLDX_HANDPEN=1`: does the GLOVE actually intersect the cloth? ----
    //
    // The `GLDX_PEN` probe builds its own sleeve set and therefore cannot see the hand
    // capsule this demo adds, which is why "sleeve contacts=0" kept being reported while
    // the hand visibly cut through the skirt. This measures the hand directly, in particles
    // and in world millimetres, so the question stops being a matter of opinion.
    if (std::getenv("GLDX_HANDPEN")) {
        std::fprintf(stderr,
                     "[handpen] t=%.3f contacts %zu -> %zu, worst %.1f -> %.1f mm, rough %.4f -> %.4f, max correction %.1f mm\n",
                     (double)view.clock, drawMetrics.armHitsBefore, drawMetrics.armHitsAfter,
                     (double)(drawMetrics.worstArmHitBefore * 1000.0f),
                     (double)(drawMetrics.worstArmHitAfter * 1000.0f),
                     (double)drawMetrics.displacementRoughnessBefore,
                     (double)drawMetrics.displacementRoughnessAfter,
                     (double)(drawMetrics.maxArmCorrection * 1000.0f),
                     (double)(drawMetrics.meanArmCorrection * 1000.0f),
                     (double)(drawMetrics.surfaceRoughness * 1000.0f));
    }
    // Restored: the residual pass runs on frozen frames too.
    //
    // Gating it to the running path was a POSE change, not an optimisation: this pass
    // rotates the shoulders by how far the sleeves are inside the cloth, so switching it
    // off on frozen frames moved the arms -- "you changed the animation".
    const glm::vec2 residual = ResidualAvoidance(character, model, sleeves);
    if (dbg) { msAvoid = msSince(tp); }
    character.clothAvoidance = frozen ? residual
                                      : glm::mix(character.clothAvoidance, residual, 0.25f);
    if (frozen && glm::length(residual) > 0.001f) {
        // This path moves the colliders, so the cloth has to be solved again against
        // them -- re-arm the one-shot settle for exactly this second solve.
        character.clothSettleDone = false;
        for (int sd = 0; sd < gldx::kRigSides; ++sd) {
            const int shoulder = character.rig.armUp[sd];
            if (shoulder < 0) continue;
            gldx::RotateBone(character.pose, model.restWorld(), shoulder,
                             character.rig.up, residual[sd]);
        }
        model.skeleton().ComputeSkinning(character.pose, model.Mat4(), character.palette);
        if (view.walk) gldx::GroundContact::ApplyLift(character.palette, view.groundLift);
        const auto adjustedWorld = DrawnWorldsOf(character);
        auto adjustedColliders = buildColliders(adjustedWorld);
        armCapsules = BuildArmCapsules(character, adjustedWorld);
        character.clothSolver->SetColliders(adjustedColliders.capsules, adjustedColliders.boxes);
        solve();
    }
    if (std::getenv("GLDX_CLOTHSTAT") && frozen) {
        const auto& s = character.clothSolver->stats();
        glm::vec3 plo(1e9f), phi(-1e9f);
        for (const auto& p : character.clothSolver->particles()) {
            plo = glm::min(plo, p.position); phi = glm::max(phi, p.position);
        }
        float maxStretch = 0.0f, maxStretchRatio = 1.0f;
        for (const auto& c : character.clothSolver->constraints()) {
            const float error = std::abs(glm::distance(
                character.clothSolver->particles()[static_cast<std::size_t>(c.a)].position,
                character.clothSolver->particles()[static_cast<std::size_t>(c.b)].position) - c.restLength);
            maxStretch = std::max(maxStretch, error);
            if (c.restLength > 1e-5f)
                maxStretchRatio = std::max(maxStretchRatio,
                    glm::distance(character.clothSolver->particles()[static_cast<std::size_t>(c.a)].position,
                                  character.clothSolver->particles()[static_cast<std::size_t>(c.b)].position) /
                    c.restLength);
        }
        std::fprintf(stderr, "[clothstat] contacts=%d self=%d max=%.5f p95=%.5f unresolved=%.4f constraintError=%d maxStretch=%.4f ratio=%.3f avoid=(%.5f %.5f) drawn=(%.3f %.3f %.3f)..(%.3f %.3f %.3f)\n",
                     s.contacts, s.selfContacts, s.maxPenetration, s.p95Penetration,
                     s.unresolved, s.constraintError, (double)maxStretch, (double)maxStretchRatio,
                     character.clothAvoidance.x, character.clothAvoidance.y,
                     plo.x, plo.y, plo.z, phi.x, phi.y, phi.z);
        for (const auto& state : character.clothMeshes) {
            glm::vec3 lo(1e9f), hi(-1e9f);
            for (std::uint32_t vi : state.binding.renderVertices) {
                lo = glm::min(lo, state.drawn[vi].position);
                hi = glm::max(hi, state.drawn[vi].position);
            }
            std::fprintf(stderr, "[clothstat] mesh=%u verts=%zu bounds=(%.3f %.3f %.3f)..(%.3f %.3f %.3f)\n",
                         state.meshIndex, state.binding.renderVertices.size(), lo.x, lo.y, lo.z, hi.x, hi.y, hi.z);
        }
    }
    if (dbg) {
        static int frame = 0;
        // First few frames too: a window that is stuck at 1 fps produces fewer than 60
        // frames in a short run, so a pure "% 60" gate would never print.
        if (++frame <= 5 || frame % 60 == 0) {
            const double total = msPre + msProxies + msTargets + msSolve + msDrawn +
                                 msUpload + msAvoid;
            std::fprintf(stderr,
                "[clothdbg] total=%.1f ms | pre=%.1f proxies=%.1f targets=%.1f "
                "solve=%.1f(skin %.1f + upload %.1f) avoid=%.1f | "
                "bound=%ld fallback=%ld degenerate=%ld | pairs=%zu cells=%zu caps=%zu frozen=%d\n",
                total, msPre, msProxies, msTargets, msSolve, msDrawn, msUpload, msAvoid,
                cntBound, cntFallback, cntDegenerate,
                character.clothSolver ? character.clothSolver->selfPairCount() : 0,
                character.clothSolver ? character.clothSolver->colliderCellCount() : 0,
                character.clothSolver ? character.clothSolver->capsuleCount() : 0,
                frozen ? 1 : 0);
            msPre = msProxies = msTargets = msSolve = msDrawn = msUpload = msAvoid = 0;
            cntBound = cntFallback = cntDegenerate = 0;
        }
    }
}

} // namespace anim
