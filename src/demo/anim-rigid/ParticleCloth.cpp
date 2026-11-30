#include <algorithm>
#include <array>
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

} // namespace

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
            if (weight > 0.05f) verts.push_back(vi);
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

    float cellSize = 0.035f;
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
    if (rest.size() > 1200) {
        clusters.clear(); rest.clear(); owners.clear(); cellSize = 0.050f;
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
    params.iterations = 5;
    params.thickness = 0.003f;
    params.friction = 0.42f;
    character.clothSolver = std::make_unique<gldx::ClothSolver>();
    character.clothSolver->Initialize(std::move(particles), std::move(constraints), std::move(simTriangles), params);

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
            bool found = false;
            for (const auto& tri : incident[nearest]) {
                const glm::vec3 a = rest[tri[0]], b = rest[tri[1]], c3 = rest[tri[2]];
                const glm::vec3 v0 = b - a, v1 = c3 - a, v2 = p - a;
                const float d00 = glm::dot(v0, v0), d01 = glm::dot(v0, v1);
                const float d11 = glm::dot(v1, v1), d20 = glm::dot(v2, v0), d21 = glm::dot(v2, v1);
                const float den = d00 * d11 - d01 * d01;
                if (std::abs(den) < 1e-12f) continue;
                const float v = (d11 * d20 - d01 * d21) / den;
                const float w = (d00 * d21 - d01 * d20) / den;
                const float u = 1.0f - v - w;
                if (u >= -0.02f && v >= -0.02f && w >= -0.02f) {
                    state.binding.barycentric[i] = {std::max(u, 0.0f), std::max(v, 0.0f), std::max(w, 0.0f)};
                    state.binding.renderSimulationTriangles[i] = tri;
                    found = true; break;
                }
            }
            if (!found) {
                state.binding.barycentric[i] = {1.0f, 0.0f, 0.0f};
                if (!incident[nearest].empty()) state.binding.renderSimulationTriangles[i] = incident[nearest].front();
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

void RunParticleCloth(Character& character, View& view, const gldx::RiggedModel& model,
                      float frameDt) {
    if (!character.particleCloth || !character.clothSolver) return;
    const bool frozen = view.freezeAt > 0.0f && view.clock >= static_cast<double>(view.freezeAt);
    if (frozen && !character.clothSettled) {
        character.clothAvoidance = glm::vec2(0.0f);
        character.clothSettled = true;
    } else if (!frozen) {
        character.clothSettled = false;
    }

    auto posedSleeves = [&](const std::vector<glm::mat4>& world) {
        return PosedSleeveProxies(character, model, world);
    };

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

    const auto world = DrawnWorldsOf(character);
    // restWorld() is only populated after upload, so the bind root of the shape goals
    // can be derived here at the earliest. It must match ComputeWorld(pose, Mat4()) space.
    if (!character.clothShapeValid && character.rig.hips >= 0 &&
        static_cast<std::size_t>(character.rig.hips) < character.model.restWorld().size()) {
        character.clothShapeBindRoot = character.model.Mat4() *
            character.model.restWorld()[static_cast<std::size_t>(character.rig.hips)];
        character.clothShapeValid = true;
    }
    gldx::ClothProxySet colliders = gldx::BuildBodyProxySet(model.skeleton(), character.rig, world);
    const auto sleeves = posedSleeves(world);
    colliders.capsules.insert(colliders.capsules.end(), sleeves.capsules.begin(), sleeves.capsules.end());
    colliders.boxes.insert(colliders.boxes.end(), sleeves.boxes.begin(), sleeves.boxes.end());
    character.clothSolver->SetColliders(colliders.capsules, colliders.boxes);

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
    auto updateDrawn = [&] {
        for (auto& state : character.clothMeshes) {
            state.drawn = state.original;
            std::size_t selected = 0;
            for (std::size_t vi = 0; vi < state.drawn.size(); ++vi) {
                if (selected < state.binding.renderVertices.size() &&
                    vi == state.binding.renderVertices[selected]) {
                    const std::size_t i = selected++;
                    const auto& bary = state.binding.barycentric[i];
                    const auto& simTri = state.binding.renderSimulationTriangles[i];
                    const auto& particlesNow = character.clothSolver->particles();
                    const glm::vec3 pa = particlesNow[simTri[0]].position;
                    const glm::vec3 pb = particlesNow[simTri[1]].position;
                    const glm::vec3 pc = particlesNow[simTri[2]].position;
                    const glm::vec3 p = pa * bary[0] + pb * bary[1] + pc * bary[2];
                    glm::vec3 n = glm::cross(pb - pa, pc - pa);
                    if (glm::dot(n, n) <= 1e-12f) n = state.original[vi].normal;
                    else n = glm::normalize(n);
                    state.drawn[vi].position = p;
                    state.drawn[vi].normal = n;
                } else {
                    state.drawn[vi].position = SkinPosition(state.original[vi], character.palette);
                    state.drawn[vi].normal = SkinNormal(state.original[vi], character.palette);
                }
            }
        }
    };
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
            for (const auto& part : parts) {
                glm::vec3 goal = part.rest + hipsMove;
                goal.y = std::max(goal.y, 0.03f);
                goals.push_back(goal);
            }
            character.clothSolver->SetShapeTargets(std::move(goals), 0.08f);
        }
        character.clothSolver->SetPinned(pins, targets);
        if (frozen) {
            character.clothSolver->Reset();
            character.clothSolver->SetPinned(pins, targets);
            character.clothSolver->Settle(600);
        } else {
            character.clothSolver->Step(std::clamp(frameDt, 0.0f, 0.05f));
        }
        updateDrawn();
        for (const auto& state : character.clothMeshes)
            character.model.meshes()[state.meshIndex].UpdateVertices(state.drawn);
    };
    solve();
    const glm::vec2 residual = ResidualAvoidance(character, model, sleeves);
    character.clothAvoidance = frozen ? residual
        : glm::mix(character.clothAvoidance, residual, 0.25f);
    if (frozen && glm::length(residual) > 0.001f) {
        for (int sd = 0; sd < gldx::kRigSides; ++sd) {
            const int shoulder = character.rig.armUp[sd];
            if (shoulder < 0) continue;
            gldx::RotateBone(character.pose, model.restWorld(), shoulder,
                             character.rig.up, residual[sd]);
        }
        model.skeleton().ComputeSkinning(character.pose, model.Mat4(), character.palette);
        if (view.walk) gldx::GroundContact::ApplyLift(character.palette, view.groundLift);
        const auto adjustedWorld = DrawnWorldsOf(character);
        const auto adjustedSleeves = posedSleeves(adjustedWorld);
        auto adjustedColliders = gldx::BuildBodyProxySet(model.skeleton(), character.rig, adjustedWorld);
        adjustedColliders.capsules.insert(adjustedColliders.capsules.end(),
                                          adjustedSleeves.capsules.begin(), adjustedSleeves.capsules.end());
        adjustedColliders.boxes.insert(adjustedColliders.boxes.end(),
                                       adjustedSleeves.boxes.begin(), adjustedSleeves.boxes.end());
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
}

} // namespace anim
