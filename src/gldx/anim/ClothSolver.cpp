module;

#include "gldx/gmf.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <exception>
#include <utility>

module gldx;

namespace gldx {
namespace {

constexpr float kEps = 1.0e-7f;
constexpr float kMaxSpeed = 20.0f;
constexpr float kMaxFrameDt = 0.1f;
// Macro steps a single Step() may run, i.e. how far the cloth may catch up per frame.
//
// This is the knob that makes the cloth a self-reinforcing load: a slow frame integrates a
// larger dt, the accumulator saturates, and the frame runs the maximum number of steps --
// measured 6 steps -> 16 ms median, 3 steps -> 8 ms, with the same 1,890-particle solve.
// Cloth that runs at 2x real time on a slow frame is not a visible problem (it is a
// simulation, not a recording), so the cap is halved. Settle() bypasses this cap entirely,
// which is why the frozen reference frames are unaffected.
constexpr std::uint64_t kMaxMacroSteps = 3;

bool Near(const glm::vec3& a, const glm::vec3& b, float epsilon = 1.0e-6f) {
    return glm::length(a - b) <= epsilon;
}

bool SameBits(const glm::vec3& a, const glm::vec3& b) {
    for (int i = 0; i < 3; ++i) {
        if (std::bit_cast<std::uint32_t>(a[i]) != std::bit_cast<std::uint32_t>(b[i])) return false;
    }
    return true;
}

struct SegmentContact {
    glm::vec3 a{0.0f};
    glm::vec3 b{0.0f};
    float s = 0.0f;
    float t = 0.0f;
};

SegmentContact ClosestSegments(const glm::vec3& p1, const glm::vec3& q1,
                               const glm::vec3& p2, const glm::vec3& q2) {
    const glm::vec3 d1 = q1 - p1;
    const glm::vec3 d2 = q2 - p2;
    const glm::vec3 r = p1 - p2;
    const float a = glm::dot(d1, d1);
    const float e = glm::dot(d2, d2);
    const float f = glm::dot(d2, r);
    float s = 0.0f;
    float t = 0.0f;
    if (a <= kEps * kEps && e <= kEps * kEps) return {p1, p2, 0.0f, 0.0f};
    if (a <= kEps * kEps) {
        t = glm::clamp(f / e, 0.0f, 1.0f);
    } else {
        const float c = glm::dot(d1, r);
        if (e <= kEps * kEps) {
            s = glm::clamp(-c / a, 0.0f, 1.0f);
        } else {
            const float b = glm::dot(d1, d2);
            const float denominator = a * e - b * b;
            if (denominator > kEps * kEps) s = glm::clamp((b * f - c * e) / denominator, 0.0f, 1.0f);
            t = (b * s + f) / e;
            if (t < 0.0f) {
                t = 0.0f;
                s = glm::clamp(-c / a, 0.0f, 1.0f);
            } else if (t > 1.0f) {
                t = 1.0f;
                s = glm::clamp((b - c) / a, 0.0f, 1.0f);
            }
        }
    }
    return {p1 + d1 * s, p2 + d2 * t, s, t};
}

} // namespace

bool ClothSolver::Finite(const glm::vec3& value) noexcept {
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

const std::vector<ClothParticle>& ClothSolver::particles() const noexcept {
    return particles_;
}

const std::vector<ClothDistanceConstraint>& ClothSolver::constraints() const noexcept {
    return constraints_;
}

const ClothSolverStats& ClothSolver::stats() const noexcept {
    return stats_;
}

float ClothSolver::accumulator() const noexcept {
    return accumulator_;
}

void ClothSolver::SanitizeParams() {
    params_.fixedDt = std::isfinite(params_.fixedDt) ? std::clamp(params_.fixedDt, 1.0e-4f, 0.1f)
                                                    : 1.0f / 120.0f;
    params_.gravity = std::isfinite(params_.gravity) ? std::clamp(params_.gravity, -1.0e4f, 1.0e4f) : 0.0f;
    params_.substeps = std::clamp(params_.substeps, 1, 16);
    params_.iterations = std::clamp(params_.iterations, 1, 64);
    params_.structuralStiffness = std::isfinite(params_.structuralStiffness)
        ? std::clamp(params_.structuralStiffness, 0.0f, 1.0f) : 1.0f;
    params_.shearStiffness = std::isfinite(params_.shearStiffness)
        ? std::clamp(params_.shearStiffness, 0.0f, 1.0f) : 0.65f;
    params_.bendStiffness = std::isfinite(params_.bendStiffness)
        ? std::clamp(params_.bendStiffness, 0.0f, 1.0f) : 0.12f;
    params_.damping = std::isfinite(params_.damping) ? std::clamp(params_.damping, 0.0f, 1.0f) : 0.985f;
    params_.thickness = std::isfinite(params_.thickness) ? std::clamp(params_.thickness, 0.0f, 1.0f) : 0.003f;
    params_.friction = std::isfinite(params_.friction) ? std::clamp(params_.friction, 0.0f, 1.0f) : 0.35f;
    params_.selfCollisionEvery = std::clamp(params_.selfCollisionEvery, 1, 1024);
}

void ClothSolver::Initialize(std::vector<ClothParticle> particles,
                             std::vector<ClothDistanceConstraint> constraints,
                             std::vector<std::uint32_t> triangles, ClothParams params) {
    particles_ = std::move(particles);
    constraints_ = std::move(constraints);
    params_ = params;
    SanitizeParams();
    capsules_.clear();
    pinTargets_.assign(particles_.size(), glm::vec3(0.0f));
    adjacent_.assign(particles_.size(), {});
    lambdas_.assign(constraints_.size(), 0.0f);
    triangles_.clear();
    excludedEdges_.clear();
    for (std::size_t i = 0; i < particles_.size(); ++i) {
        ClothParticle& p = particles_[i];
        if (!Finite(p.rest)) p.rest = glm::vec3(0.0f);
        if (!Finite(p.position)) p.position = p.rest;
        if (!Finite(p.previous)) p.previous = p.position;
        if (!Finite(p.velocity)) p.velocity = glm::vec3(0.0f);
        if (!std::isfinite(p.invMass) || p.invMass < 0.0f) p.invMass = 1.0f;
        if (p.invMass == 0.0f) pinTargets_[i] = p.position;
    }
    const std::size_t count = particles_.size();
    for (ClothDistanceConstraint& c : constraints_) {
        c.a = (c.a >= 0 && static_cast<std::size_t>(c.a) < count) ? c.a : -1;
        c.b = (c.b >= 0 && static_cast<std::size_t>(c.b) < count) ? c.b : -1;
        if (!std::isfinite(c.restLength) || c.restLength < 0.0f) c.restLength = 0.0f;
        if (c.a < 0 || c.b < 0 || c.a == c.b) continue;
        Edge edge{static_cast<std::uint32_t>(std::min(c.a, c.b)),
                  static_cast<std::uint32_t>(std::max(c.a, c.b))};
        adjacent_[static_cast<std::size_t>(edge[0])].push_back(edge[1]);
        adjacent_[static_cast<std::size_t>(edge[1])].push_back(edge[0]);
        excludedEdges_.push_back(edge);
    }
    triangles_.reserve(triangles.size() / 3);
    for (std::size_t i = 0; i + 2 < triangles.size(); i += 3) {
        std::array<std::uint32_t, 3> triangle{triangles[i], triangles[i + 1], triangles[i + 2]};
        if (triangle[0] >= count || triangle[1] >= count || triangle[2] >= count) continue;
        if (triangle[0] == triangle[1] || triangle[0] == triangle[2] || triangle[1] == triangle[2]) continue;
        for (int e = 0; e < 3; ++e) {
            Edge edge{triangle[static_cast<std::size_t>(e)], triangle[static_cast<std::size_t>((e + 1) % 3)]};
            if (edge[0] > edge[1]) std::swap(edge[0], edge[1]);
            adjacent_[edge[0]].push_back(edge[1]);
            adjacent_[edge[1]].push_back(edge[0]);
            excludedEdges_.push_back(edge);
        }
        triangles_.push_back(triangle);
    }
    for (std::vector<std::uint32_t>& neighbours : adjacent_) {
        std::sort(neighbours.begin(), neighbours.end());
        neighbours.erase(std::unique(neighbours.begin(), neighbours.end()), neighbours.end());
    }
    std::sort(excludedEdges_.begin(), excludedEdges_.end());
    excludedEdges_.erase(std::unique(excludedEdges_.begin(), excludedEdges_.end()), excludedEdges_.end());
    penetrations_.clear();
    ClearContacts();
}

void ClothSolver::ClearContacts() {
    stats_ = {};
    penetrations_.clear();
    broadphase_.clear();
    selfPairs_.clear();
    recordContacts_ = false;
}

void ClothSolver::Reset() {
    accumulator_ = 0.0f;
    macroSteps_ = 0;
    for (std::size_t i = 0; i < particles_.size(); ++i) {
        ClothParticle& p = particles_[i];
        p.position = (p.invMass == 0.0f) ? pinTargets_[i] : p.rest;
        p.previous = p.position;
        p.velocity = glm::vec3(0.0f);
    }
    ClearContacts();
    // Drop the collider motion history too. `CapsuleBounds::sweep` is a cross-frame
    // quantity, and a settle that starts from a Reset() must not inherit "how far the arm
    // travelled on the frames before the freeze" -- that is the same class of bug as the
    // old settle gate: the frozen image then depends on the frame count, and two runs of
    // the identical command line differ (measured: 22,305 bytes).
    capsulePrevMid_.assign(capsulePrevMid_.size(), glm::vec3(0.0f));
    // ... and the sweep that was already computed for THIS frame from that history: the
    // caller runs SetColliders() before Reset(), so clearing only the history here would
    // still leave the settle using a sweep derived from the frames before the freeze.
    for (CapsuleBounds& bounds : capsuleBounds_) bounds.sweep = glm::vec3(0.0f);
    EnforcePins();
}

void ClothSolver::SetPinned(std::vector<std::uint32_t> indices, const std::vector<glm::vec3>& targets) {
    if (indices.size() != targets.size()) return;
    for (std::size_t i = 0; i < indices.size(); ++i) {
        if (indices[i] >= particles_.size()) continue;
        ClothParticle& p = particles_[indices[i]];
        p.invMass = 0.0f;
        pinTargets_[indices[i]] = Finite(targets[i]) ? targets[i] : p.rest;
        p.position = pinTargets_[indices[i]];
        p.previous = p.position;
        p.velocity = glm::vec3(0.0f);
    }
}

void ClothSolver::SetColliders(const std::vector<Capsule>& capsules,
                               const std::vector<OrientedBox>& boxes) {
    capsules_.clear();
    capsules_.reserve(capsules.size());
    for (const Capsule& capsule : capsules) {
        if (!Finite(capsule.a) || !Finite(capsule.b) || !std::isfinite(capsule.radius)) continue;
        Capsule c = capsule;
        c.radius = std::clamp(c.radius, 0.0f, 1.0e3f);
        capsules_.push_back(c);
    }
    capsuleBounds_.clear();
    capsuleBounds_.reserve(capsules_.size());
    capsulePrevMid_.resize(capsules_.size(), glm::vec3(0.0f));
    for (std::size_t i = 0; i < capsules_.size(); ++i) {
        const Capsule& capsule = capsules_[i];
        CapsuleBounds bounds;
        bounds.reach = std::max(capsule.radius + params_.thickness, 0.0f);
        bounds.lo = glm::min(capsule.a, capsule.b) - bounds.reach;
        bounds.hi = glm::max(capsule.a, capsule.b) + bounds.reach;
        // How far this collider travelled since the previous frame. A sleeve that has just
        // swept through the skirt must drag the fabric ALONG its own motion, not push it
        // away from the capsule and not lift it: the cloth lags behind the arm, which is
        // what "the skirt yields around the thigh" looks like. First frame has no history,
        // so the sweep is zero and the plain radial push applies.
        const glm::vec3 mid = 0.5f * (capsule.a + capsule.b);
        if (i < capsulePrevMid_.size() && glm::dot(capsulePrevMid_[i], capsulePrevMid_[i]) > 1e-12f) {
            bounds.sweep = mid - capsulePrevMid_[i];
        }
        capsulePrevMid_[i] = mid;
        capsuleBounds_.push_back(bounds);
    }
    boxes_.clear();
    for (const OrientedBox& box : boxes) {
        if (!Finite(box.center)) continue;
        OrientedBox b = box;
        for (int axis = 0; axis < 3; ++axis)
            b.halfExtents[axis] = std::isfinite(b.halfExtents[axis])
                ? std::clamp(b.halfExtents[axis], 0.0f, 1.0e3f) : 0.0f;
        boxes_.push_back(b);
    }
}

void ClothSolver::SetShapeTargets(std::vector<glm::vec3> targets, float stiffness) {
    if (targets.size() != particles_.size()) {
        shapeTargets_.clear();
        shapeStiffness_ = 0.0f;
        return;
    }
    shapeTargets_ = std::move(targets);
    shapeStiffness_ = std::clamp(stiffness, 0.0f, 1.0f);
}

void ClothSolver::ApplyShapeTargets() {
    if (shapeStiffness_ <= 0.0f || shapeTargets_.size() != particles_.size()) return;
    for (std::size_t i = 0; i < particles_.size(); ++i) {
        ClothParticle& p = particles_[i];
        if (p.invMass == 0.0f) continue;
        const glm::vec3& target = shapeTargets_[i];
        if (!Finite(target)) continue;
        p.position += (target - p.position) * shapeStiffness_;
    }
}

void ClothSolver::EnforcePins() {
    for (std::size_t i = 0; i < particles_.size(); ++i) {
        if (particles_[i].invMass == 0.0f) particles_[i].position = pinTargets_[i];
    }
}

glm::vec3 ClothSolver::FallbackNormal(std::size_t index, const Capsule& capsule) const {
    const glm::vec3 radial = particles_[index].rest - ClosestPointOnSegment(capsule.a, capsule.b, particles_[index].rest);
    if (glm::dot(radial, radial) > kEps * kEps) return glm::normalize(radial);
    const glm::vec3 axis = capsule.b - capsule.a;
    if (glm::dot(axis, axis) > kEps * kEps) {
        const glm::vec3 unit = glm::normalize(axis);
        const glm::vec3 seed = std::abs(unit.x) < 0.9f ? glm::vec3(1.0f, 0.0f, 0.0f)
                                                   : glm::vec3(0.0f, 1.0f, 0.0f);
        const glm::vec3 perpendicular = glm::cross(unit, seed);
        if (glm::dot(perpendicular, perpendicular) > kEps * kEps) return glm::normalize(perpendicular);
    }
    return glm::vec3(0.0f, 0.0f, 1.0f);
}

void ClothSolver::Integrate(float dt) {
    const float damping = std::pow(params_.damping, dt * 120.0f);
    for (std::size_t i = 0; i < particles_.size(); ++i) {
        ClothParticle& p = particles_[i];
        if (p.invMass == 0.0f) {
            p.position = pinTargets_[i];
            p.previous = p.position;
            continue;
        }
        const glm::vec3 oldPrevious = p.previous;
        p.previous = p.position;
        const glm::vec3 displacement = (p.previous - oldPrevious) * damping;
        p.position += displacement + glm::vec3(0.0f, params_.gravity * dt * dt, 0.0f);
        if (!Finite(p.position)) {
            p.position = p.rest;
            p.previous = p.rest;
        }
    }
}

void ClothSolver::ProjectDistances(float dt) {
    std::fill(lambdas_.begin(), lambdas_.end(), 0.0f);
    // Softness depends on the constraint KIND, not on the constraint: three distinct
    // values for the whole array. Computing pow() inside the loop cost 6,057 calls per
    // invocation and this runs 10 times per macro step -- 363k std::pow per frame for
    // three numbers. Same arithmetic, same bits (still a division by dt*dt).
    const float dt2 = dt * dt;
    const float softnessByKind[3] = {
        static_cast<float>(std::pow(1.0f - params_.structuralStiffness, 3)),
        static_cast<float>(std::pow(1.0f - params_.shearStiffness, 3)),
        static_cast<float>(std::pow(1.0f - params_.bendStiffness, 3)),
    };
    for (std::size_t i = 0; i < constraints_.size(); ++i) {
        const ClothDistanceConstraint& c = constraints_[i];
        if (c.a < 0 || c.b < 0 || c.a == c.b) continue;
        ClothParticle& a = particles_[static_cast<std::size_t>(c.a)];
        ClothParticle& b = particles_[static_cast<std::size_t>(c.b)];
        const float weight = a.invMass + b.invMass;
        if (!(weight > 0.0f)) continue;
        const glm::vec3 delta = b.position - a.position;
        const float distance = glm::length(delta);
        if (!(distance > kEps)) continue;
        const float softness = softnessByKind[static_cast<int>(c.kind)];
        const float alpha = softness / dt2;
        const float deltaLambda = (-(distance - c.restLength) - alpha * lambdas_[i]) / (weight + alpha);
        lambdas_[i] += deltaLambda;
        const glm::vec3 correction = delta / distance * deltaLambda;
        a.position -= correction * a.invMass;
        b.position += correction * b.invMass;
    }
    EnforcePins();
}

void ClothSolver::ProjectCapsules() {
    if (params_.thickness <= 0.0f) return;
    for (std::size_t i = 0; i < particles_.size(); ++i) {
        ClothParticle& p = particles_[i];
        if (p.invMass == 0.0f) continue;
        for (const OrientedBox& box : boxes_) {
            const glm::vec3 delta = p.position - box.center;
            glm::vec3 local(0.0f), nearestDelta(0.0f);
            int nearestAxis = 0;
            float nearestGap = -std::numeric_limits<float>::infinity();
            for (int axis = 0; axis < 3; ++axis) {
                local[axis] = glm::dot(delta, box.axes[axis]);
                const float gap = box.halfExtents[axis] - std::abs(local[axis]);
                if (gap > nearestGap) { nearestGap = gap; nearestAxis = axis; }
                nearestDelta += box.axes[axis] * glm::clamp(local[axis], -box.halfExtents[axis], box.halfExtents[axis]);
            }
            glm::vec3 normal;
            float depth = 0.0f;
            if (nearestGap < 0.0f) {
                const glm::vec3 away = delta - nearestDelta;
                const float distance = glm::length(away);
                if (distance >= params_.thickness) continue;
                if (distance > kEps) normal = away / distance;
                else normal = box.axes[nearestAxis] * (local[nearestAxis] < 0.0f ? -1.0f : 1.0f);
                depth = params_.thickness - distance;
            } else {
                if (nearestGap >= params_.thickness) continue;
                normal = box.axes[nearestAxis] * (local[nearestAxis] < 0.0f ? -1.0f : 1.0f);
                depth = nearestGap + params_.thickness;
            }
            if (recordContacts_) {
                ++stats_.contacts;
                RecordPenetration(depth);
            }
            const float push = std::min(depth, params_.maxCollisionPush);
            p.position += normal * push;
            if (params_.friction > 0.0f) {
                const glm::vec3 motion = p.position - p.previous;
                const glm::vec3 tangent = motion - normal * glm::dot(motion, normal);
                const float tangentLength = glm::length(tangent);
                const float maxSlide = params_.friction * push;
                if (tangentLength > kEps)
                    p.position -= tangent * std::min(1.0f, maxSlide / tangentLength);
            }
        }
        for (std::size_t ci = 0; ci < capsules_.size(); ++ci) {
            const Capsule& capsule = capsules_[ci];
            // Cheap reject first, then a LAZY fallback normal.
            //
            // Both are load-bearing, and both were missing. `ClothVsCapsule` only consults
            // its fallback in one degenerate case (the sample sits exactly on the capsule
            // axis, where the radial normal is undefined), but the argument was evaluated
            // eagerly -- so 921 particles x 12 capsules x 12 passes per macro step paid for
            // a ClosestPointOnSegment+normalize almost none of them used. `sample` put
            // FallbackNormal at 98/745 samples in the whole frame (24% of MacroStep).
            const CapsuleBounds& bounds = capsuleBounds_[ci];
            const float reach = bounds.reach;
            if (!(reach > 0.0f)) continue;
            if (glm::any(glm::lessThan(p.position, bounds.lo)) ||
                glm::any(glm::greaterThan(p.position, bounds.hi))) continue;

            const CapsuleHit hit = ClothVsCapsule(p.position, capsule, params_.thickness, glm::vec3(0.0f));
            if (!hit.hit || !(hit.depth > 0.0f)) continue;
            // dist = reach - depth, so "on the axis" is exactly depth == reach. Recompute
            // the fallback only there; every other sample already has a valid radial.
            glm::vec3 normal = hit.normal;
            if (capsule.pullInward) {
                // ---- a sleeve dragging through the skirt: fabric lags BEHIND it, and down ----
                //
                // Three wrong answers came before this one, all visible on screen:
                //   * radial push -- the arm is outside the cloth, so "away from the capsule"
                //     is "outward", which pins the skirt into a flat flap with a hard edge;
                //   * push toward the body axis -- correct in the horizontal plane but it has
                //     no vertical intent, and through the distance constraints it lifts the
                //     hem ("why did the skirt go UP?");
                //   * softening the shape target -- a single stiffness for all particles, so
                //     one hand's contact changed the WHOLE skirt ("why is the whole skirt
                //     moving, is there no per-side bone?").
                // What cloth actually does is lag: the arm sweeps, the fabric trails along
                // that same horizontal direction and falls. So the correction is the capsule's
                // own sweep reversed, plus a downward component. It is applied per particle
                // that is actually inside this capsule's reach, so only the struck side moves.
                glm::vec3 sweep = bounds.sweep;
                sweep.y = 0.0f;
                const float sweepLen = glm::length(sweep);
                glm::vec3 drag(0.0f);
                if (sweepLen > 1e-5f) drag = -sweep / sweepLen;
                normal = glm::normalize(drag * 1.0f + glm::vec3(0.0f, -0.6f, 0.0f));
            }
            if (hit.depth >= reach - kEps) normal = FallbackNormal(i, capsule);
            // Deep penetration (particle inside the capsule core): the positional
            // radial can point under a limb, wrapping the cloth beneath it. The rest
            // radial is fixed over time and points to the side the cloth belongs to.
            if (hit.depth > params_.thickness) {
                const glm::vec3 restNormal = FallbackNormal(i, capsule);
                if (glm::dot(restNormal, normal) < 0.0f) normal = restNormal;
            }
            if (recordContacts_) {
                ++stats_.contacts;
                RecordPenetration(hit.depth);
            }
            const float push = std::min(hit.depth, params_.maxCollisionPush);
            p.position += normal * push;
            if (params_.friction > 0.0f) {
                const glm::vec3 motion = p.position - p.previous;
                const glm::vec3 tangent = motion - normal * glm::dot(motion, normal);
                const float tangentLength = glm::length(tangent);
                const float maxSlide = params_.friction * push;
                if (tangentLength > kEps) {
                    p.position -= tangent * std::min(1.0f, maxSlide / tangentLength);
                }
            }
        }
    }
}

void ClothSolver::RecordPenetration(float depth) {
    if (depth > 0.0f && std::isfinite(depth)) penetrations_.push_back(depth);
}

void ClothSolver::RebuildBroadphase() {
    // Rebuild means rebuild: the pair list is derived state, exactly like the grid it
    // comes from. Not clearing it here was a leak with a very long tail -- this runs
    // every `selfCollisionEvery` macro steps (3x/frame while stepping, 300x inside a
    // frozen `Settle(600)`), and `ClearContacts()` -- the only other place that empties
    // the vector -- is called from `Initialize`/`Reset` only. The list therefore grew
    // without bound and `ProjectSelfCollisions` re-projected every pair ever seen,
    // 60 passes per frame: measured 651 ms/frame of cloth against 31 ms without it,
    // worsening over time, and the frozen path could never exceed 1 fps.
    //
    // BOTH containers are derived from this frame's positions, so both are rebuilt --
    // clearing only the pair list leaves stale cells behind and the 27-cell neighbourhood
    // scan then walks a map that keeps growing (measured: 9,978 cells for 921 particles
    // within seconds), which is a second, worse version of the same leak.
    broadphase_.clear();
    selfPairs_.clear();
    const float reach = params_.selfCollisionReach > 0.0f ? params_.selfCollisionReach
                                                        : 2.0f * params_.thickness;
    const float cellSize = std::max(reach, 1.0e-4f);
    for (std::uint32_t i = 0; i < particles_.size(); ++i) {
        const ClothParticle& p = particles_[i];
        if (p.invMass == 0.0f || !Finite(p.position)) continue;
        Cell cell{};
        const std::array<float, 3> xyz{p.position.x, p.position.y, p.position.z};
        for (int axis = 0; axis < 3; ++axis) {
            const double coordinate = std::floor(static_cast<double>(xyz[static_cast<std::size_t>(axis)]) /
                                                 static_cast<double>(cellSize));
            cell[static_cast<std::size_t>(axis)] = static_cast<std::int32_t>(std::clamp(coordinate, -1000000.0, 1000000.0));
        }
        broadphase_[cell].push_back(i);
    }
    for (const auto& [cell, bucket] : broadphase_) {
        (void)cell;
        for (std::uint32_t a : bucket) {
            for (int dx = -1; dx <= 1; ++dx) {
                for (int dy = -1; dy <= 1; ++dy) {
                    for (int dz = -1; dz <= 1; ++dz) {
                        const Cell neighbour{cell[0] + dx, cell[1] + dy, cell[2] + dz};
                        const auto found = broadphase_.find(neighbour);
                        if (found == broadphase_.end()) continue;
                        for (std::uint32_t b : found->second) {
                            if (b <= a) continue;
                            const Edge edge{a, b};
                            if (!std::binary_search(excludedEdges_.begin(), excludedEdges_.end(), edge)) selfPairs_.push_back(edge);
                        }
                    }
                }
            }
        }
    }
    // The 27-cell neighbourhood visits a pair once, but the same pair can still arrive
    // twice when two particles share more than one axis-aligned cell boundary at the
    // clamp; sorting once here keeps `ProjectSelfCollisions` linear in the pair count.
    std::sort(selfPairs_.begin(), selfPairs_.end());
    selfPairs_.erase(std::unique(selfPairs_.begin(), selfPairs_.end()), selfPairs_.end());
}

void ClothSolver::ProjectSelfCollisions() {
    if (!params_.selfCollision || !(params_.thickness > 0.0f) || broadphase_.empty()) return;
    const float separation = params_.selfCollisionReach > 0.0f
                                  ? params_.selfCollisionReach
                                  : 2.0f * params_.thickness;
    for (const Edge edge : selfPairs_) {
        const std::uint32_t a = edge[0];
        const std::uint32_t b = edge[1];
        ClothParticle& pa = particles_[a];
        ClothParticle& pb = particles_[b];
        const float weight = pa.invMass + pb.invMass;
        if (!(weight > 0.0f)) continue;
        glm::vec3 delta = pb.position - pa.position;
        const float distance = glm::length(delta);
        if (!(distance < separation)) continue;
        glm::vec3 normal;
        if (distance > kEps) {
            normal = delta / distance;
        } else {
            delta = pb.rest - pa.rest;
            if (glm::dot(delta, delta) > kEps * kEps) {
                normal = glm::normalize(delta);
            } else {
                normal = (a % 2 == 0) ? glm::vec3(1.0f, 0.0f, 0.0f)
                                      : glm::vec3(-1.0f, 0.0f, 0.0f);
            }
        }
        if (recordContacts_) {
            ++stats_.selfContacts;
            RecordPenetration(separation - distance);
        }
        const float correction = (separation - distance) / weight;
        pa.position -= normal * (correction * pa.invMass);
        pb.position += normal * (correction * pb.invMass);
    }
}

void ClothSolver::ProjectEdgeCapsules() {
    if (capsules_.empty() || params_.thickness <= 0.0f) return;
    for (const ClothDistanceConstraint& c : constraints_) {
        if (c.a < 0 || c.b < 0 || c.a == c.b ||
            c.kind != ClothConstraintKind::Structural) continue;
        ClothParticle& a = particles_[static_cast<std::size_t>(c.a)];
        ClothParticle& b = particles_[static_cast<std::size_t>(c.b)];
        const float invSum = a.invMass + b.invMass;
        if (invSum <= 0.0f) continue;
        const glm::vec3 low = glm::min(a.position, b.position);
        const glm::vec3 high = glm::max(a.position, b.position);
        for (std::size_t ci = 0; ci < capsules_.size(); ++ci) {
            const Capsule& capsule = capsules_[ci];
            const CapsuleBounds& bounds = capsuleBounds_[ci];
            const float reach = bounds.reach;
            if (!(reach > 0.0f)) continue;
            if (glm::any(glm::lessThan(high, bounds.lo)) ||
                glm::any(glm::greaterThan(low, bounds.hi))) continue;
            SegmentContact contact = ClosestSegments(a.position, b.position, capsule.a, capsule.b);
            glm::vec3 away = contact.a - contact.b;
            float distance = glm::length(away);
            const glm::vec3 edge = b.position - a.position;
            const float edgeLength2 = glm::dot(edge, edge);
            if (edgeLength2 > kEps * kEps) {
                for (const glm::vec3& endpoint : {capsule.a, capsule.b}) {
                    const float s = glm::clamp(glm::dot(endpoint - a.position, edge) / edgeLength2,
                                               0.0f, 1.0f);
                    const glm::vec3 onEdge = a.position + edge * s;
                    const float candidate = glm::distance(onEdge, endpoint);
                    if (candidate < distance) {
                        distance = candidate;
                        contact = {onEdge, endpoint, s, 0.0f};
                        away = onEdge - endpoint;
                    }
                }
            }
            const float depth = reach - distance;
            if (depth <= 0.0f) continue;
            glm::vec3 normal;
            if (distance > kEps) normal = away / distance;
            else {
                const glm::vec3 axis = capsule.b - capsule.a;
                normal = glm::cross(axis, edge);
                if (glm::dot(normal, normal) <= kEps * kEps) {
                    const glm::vec3 unit = glm::dot(axis, axis) > kEps * kEps
                        ? glm::normalize(axis) : glm::normalize(edge);
                    const glm::vec3 seed = std::abs(unit.x) < 0.9f
                        ? glm::vec3(1.0f, 0.0f, 0.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
                    normal = glm::cross(unit, seed);
                }
                normal = glm::normalize(normal);
            }
            const float wa = 1.0f - contact.s;
            const float wb = contact.s;
            const float denominator = a.invMass * wa * wa + b.invMass * wb * wb;
            if (denominator <= 0.0f) continue;
            const float translation = std::min(depth, params_.maxCollisionPush);
            a.position += normal * (translation * a.invMass * wa * wa / denominator);
            b.position += normal * (translation * b.invMass * wb * wb / denominator);
            if (recordContacts_) {
                ++stats_.contacts;
                RecordPenetration(depth);
            }
        }
    }
}

void ClothSolver::FinishVelocities(float dt) {
    EnforcePins();
    for (std::size_t i = 0; i < particles_.size(); ++i) {
        ClothParticle& p = particles_[i];
        if (p.invMass == 0.0f) {
            p.previous = p.position;
            p.velocity = glm::vec3(0.0f);
            continue;
        }
        glm::vec3 velocity = (p.position - p.previous) / dt;
        const float speed = glm::length(velocity);
        if (!Finite(velocity) || !std::isfinite(speed)) {
            velocity = glm::vec3(0.0f);
        } else if (speed > kMaxSpeed) {
            velocity *= kMaxSpeed / speed;
        }
        p.velocity = velocity;
    }
}

void ClothSolver::MeasureStats() {
    if (!penetrations_.empty()) {
        stats_.maxPenetration = *std::max_element(penetrations_.begin(), penetrations_.end());
        std::sort(penetrations_.begin(), penetrations_.end());
        const std::size_t rank = static_cast<std::size_t>(std::ceil(0.95 * static_cast<double>(penetrations_.size()))) - 1;
        stats_.p95Penetration = penetrations_[rank];
    }
    if (params_.thickness > 0.0f) {
        for (std::size_t i = 0; i < particles_.size(); ++i) {
            if (particles_[i].invMass == 0.0f) continue;
            for (const Capsule& capsule : capsules_) {
                const CapsuleHit hit = ClothVsCapsule(particles_[i].position, capsule, params_.thickness,
                                                      FallbackNormal(i, capsule));
                if (hit.hit) stats_.unresolved = std::max(stats_.unresolved, hit.depth);
            }
        }
    }
    if (params_.selfCollision && params_.thickness > 0.0f) {
    const float separation = params_.selfCollisionReach > 0.0f
                                  ? params_.selfCollisionReach
                                  : 2.0f * params_.thickness;
        for (const Edge edge : selfPairs_) {
            const float depth = separation - glm::distance(particles_[edge[0]].position, particles_[edge[1]].position);
            if (depth > 0.0f) stats_.unresolved = std::max(stats_.unresolved, depth);
        }
    }
    // The public counter is integral, so report violations rather than truncating metres.
    for (const ClothDistanceConstraint& c : constraints_) {
        if (c.a < 0 || c.b < 0 || c.a == c.b) continue;
        const float error = std::abs(glm::distance(particles_[static_cast<std::size_t>(c.a)].position,
                                                  particles_[static_cast<std::size_t>(c.b)].position) - c.restLength);
        if (std::isfinite(error) && error > 1.0e-5f) ++stats_.constraintError;
    }
}

void ClothSolver::MacroStep() {
    stats_ = {};
    penetrations_.clear();
    const float dt = params_.fixedDt / static_cast<float>(params_.substeps);
    const bool collideSelf = params_.selfCollision && (macroSteps_ % static_cast<std::uint64_t>(params_.selfCollisionEvery) == 0);
    if (collideSelf) RebuildBroadphase();
    for (int substep = 0; substep < params_.substeps; ++substep) {
        Integrate(dt);
        ApplyShapeTargets();
        for (int iteration = 0; iteration < params_.iterations; ++iteration) {
            ProjectDistances(dt);
            recordContacts_ = substep == 0 && iteration == 0;
            ProjectCapsules();
            if (collideSelf) ProjectSelfCollisions();
        }
        ProjectEdgeCapsules();
        ProjectCapsules();
        recordContacts_ = false;
        FinishVelocities(dt);
    }
    ++macroSteps_;
    MeasureStats();
}

void ClothSolver::Step(float frameDt) {
    if (particles_.empty()) return;
    const float dt = std::isfinite(frameDt) ? std::clamp(frameDt, 0.0f, kMaxFrameDt) : 0.0f;
    accumulator_ = std::min(accumulator_ + dt, kMaxMacroSteps * params_.fixedDt);
    std::uint64_t steps = 0;
    while (accumulator_ >= params_.fixedDt && steps < kMaxMacroSteps) {
        MacroStep();
        accumulator_ -= params_.fixedDt;
        ++steps;
    }
}

void ClothSolver::OffsetParticles(const std::vector<glm::vec3>& offsets) {
    const std::size_t count = std::min(offsets.size(), particles_.size());
    for (std::size_t i = 0; i < count; ++i) {
        if (particles_[i].invMass == 0.0f) continue;
        const glm::vec3& d = offsets[i];
        if (!Finite(d)) continue;
        particles_[i].position += d;
    }
}

void ClothSolver::Settle(int maxMacroSteps) {
    accumulator_ = 0.0f;
    for (ClothParticle& p : particles_) {
        p.previous = p.position;
        p.velocity = glm::vec3(0.0f);
    }
    const int limit = std::clamp(maxMacroSteps, 0, 100000);
    std::vector<glm::vec3> before;
    before.reserve(particles_.size());
    int stableSteps = 0;
    for (int step = 0; step < limit; ++step) {
        before.clear();
        for (const ClothParticle& p : particles_) before.push_back(p.position);
        MacroStep();
        float residual = stats_.unresolved;
        for (const ClothDistanceConstraint& c : constraints_) {
            if (c.a < 0 || c.b < 0 || c.a == c.b) continue;
            residual = std::max(residual, std::abs(glm::distance(particles_[static_cast<std::size_t>(c.a)].position,
                                                                 particles_[static_cast<std::size_t>(c.b)].position) - c.restLength));
        }
        for (std::size_t i = 0; i < particles_.size(); ++i) {
            if (particles_[i].invMass != 0.0f) {
                residual = std::max(residual, glm::distance(particles_[i].position, before[i]));
            }
        }
        stableSteps = (std::isfinite(residual) && residual < 1.0e-6f) ? stableSteps + 1 : 0;
        if (stableSteps >= 12) break;
    }
}

std::string ClothSolver::SelfTest() {
    std::string fail;
    const auto check = [&](const char* name, bool ok) {
        if (!ok) {
            fail += name;
            fail += '\n';
        }
    };
    try {
        {
            ClothSolver solver;
            std::vector<ClothParticle> particles(2);
            particles[0].rest = particles[0].position = particles[0].previous = glm::vec3(0.0f);
            particles[1].rest = particles[1].position = particles[1].previous = glm::vec3(1.0f, 0.0f, 0.0f);
            solver.Initialize(particles, {}, {});
            solver.SetPinned({0}, {glm::vec3(0.0f)});
            const glm::vec3 target(0.25f, 0.5f, -0.125f);
            solver.SetPinned({0}, {target});
            solver.Step(1.0f / 60.0f);
            check("selftest: pin position", SameBits(solver.particles()[0].position, target));
            check("selftest: pin previous", SameBits(solver.particles()[0].previous, target));
            check("selftest: pin velocity", solver.particles()[0].velocity == glm::vec3(0.0f));
            check("selftest: pin inverse mass", solver.particles()[0].invMass == 0.0f);
        }
        {
            ClothSolver solver;
            std::vector<ClothParticle> particles(2);
            particles[0].rest = particles[0].position = particles[0].previous = glm::vec3(0.0f);
            particles[1].rest = particles[1].position = particles[1].previous = glm::vec3(0.0f, 2.0f, 0.0f);
            particles[0].invMass = 0.0f;
            solver.Initialize(particles, {{0, 1, 1.0f, ClothConstraintKind::Structural}}, {});
            solver.Settle(300);
            check("selftest: distance convergence",
                  solver.stats().constraintError == 0 &&
                  std::abs(glm::distance(solver.particles()[0].position, solver.particles()[1].position) - 1.0f) < 1.0e-4f);
        }
        {
            ClothSolver solver;
            std::vector<ClothParticle> particles(1);
            solver.Initialize(particles, {}, {});
            Capsule capsule;
            capsule.a = capsule.b = glm::vec3(0.0f);
            capsule.radius = 0.1f;
            solver.SetColliders({capsule});
            solver.Step(1.0f / 120.0f);
            const ClothParticle& p = solver.particles()[0];
            check("selftest: degenerate normal finite", Finite(p.position) && Finite(p.velocity));
            check("selftest: degenerate capsule resolved", solver.stats().unresolved < 1.0e-5f);
        }
        {
            ClothSolver solver;
            std::vector<ClothParticle> particles(3);
            solver.Initialize(particles, {}, {0, 1, 2});
            solver.SetColliders({});
            solver.Step(1.0f / 120.0f);
            check("selftest: triangle neighbors excluded", solver.stats().selfContacts == 0);
            particles.resize(4);
            particles[3].position = glm::vec3(0.0f, 0.0f, 0.01f);
            solver.Initialize(particles, {{0, 3, 0.0f, ClothConstraintKind::Bend}}, {0, 1, 2});
            solver.Step(1.0f / 120.0f);
            check("selftest: constraint neighbors excluded", solver.stats().selfContacts == 0);
            particles[3].position = glm::vec3(0.0f, 0.0f, 0.001f);
            solver.Initialize(particles, {}, {0, 1, 2});
            solver.Step(1.0f / 120.0f);
            check("selftest: independent self contact", solver.stats().selfContacts > 0);
        }
        {
            ClothSolver solver;
            std::vector<ClothParticle> particles(2);
            particles[0].position = particles[0].rest = particles[0].previous = glm::vec3(0.0f);
            particles[1].position = particles[1].rest = particles[1].previous = glm::vec3(0.05f, 0.0f, 0.0f);
            solver.Initialize(particles, {{0, 1, 0.05f, ClothConstraintKind::Structural}}, {});
            solver.SetPinned({0}, {glm::vec3(0.0f)});
            solver.SetPinned({0}, {glm::vec3(1.0f, 0.0f, 0.0f)});
            solver.Step(1.0f / 120.0f);
            const ClothParticle& freeParticle = solver.particles()[1];
            glm::vec3 derivedVelocity = (freeParticle.position - freeParticle.previous) * 120.0f;
            const float derivedSpeed = glm::length(derivedVelocity);
            check("selftest: moving pin does not pollute velocity",
                  solver.particles()[0].velocity == glm::vec3(0.0f) && Finite(freeParticle.velocity) &&
                  derivedSpeed > 1.0f &&
                  Near(glm::normalize(freeParticle.velocity), glm::normalize(derivedVelocity), 1.0e-5f) &&
                  std::abs(glm::length(freeParticle.velocity) - 20.0f) < 1.0e-4f);
        }
        {
            ClothParams noGravity;
            noGravity.gravity = 0.0f;
            const glm::vec3 goal(0.0f, 0.5f, 0.0f);
            ClothSolver solver;
            std::vector<ClothParticle> particles(1);
            particles[0].position = particles[0].rest = particles[0].previous = glm::vec3(0.0f);
            solver.Initialize(particles, {}, {}, noGravity);
            solver.SetShapeTargets({goal}, 0.2f);
            for (int macro = 0; macro < 16; ++macro) solver.Step(1.0f / 120.0f);
            check("selftest: shape target holds authored shape",
                  glm::distance(solver.particles()[0].position, goal) < 0.01f);

            ClothSolver blocked;
            std::vector<ClothParticle> blockedParticles(1);
            blockedParticles[0].position = blockedParticles[0].rest = blockedParticles[0].previous = glm::vec3(0.0f);
            blocked.Initialize(blockedParticles, {}, {}, noGravity);
            blocked.SetShapeTargets({goal}, 0.2f);
            blocked.SetColliders({Capsule{glm::vec3(0.0f, 0.4f, 0.0f), glm::vec3(0.0f, 0.6f, 0.0f), 0.1f}});
            for (int macro = 0; macro < 64; ++macro) blocked.Step(1.0f / 120.0f);
            const glm::vec3 solved = blocked.particles()[0].position;
            const glm::vec3 axis = ClosestPointOnSegment(
                glm::vec3(0.0f, 0.4f, 0.0f), glm::vec3(0.0f, 0.6f, 0.0f), solved);
            check("selftest: collision outranks shape target",
                  glm::distance(solved, axis) >= 0.1f - 1.0e-3f);
        }
        {
            ClothSolver solver;
            std::vector<ClothParticle> particles(2);
            particles[0].position = particles[0].rest = particles[0].previous = glm::vec3(-0.1f, 0.0f, 0.0f);
            particles[1].position = particles[1].rest = particles[1].previous = glm::vec3(0.1f, 0.0f, 0.0f);
            solver.Initialize(particles, {{0, 1, 0.2f, ClothConstraintKind::Structural}}, {});
            solver.SetColliders({Capsule{glm::vec3(-0.01f), glm::vec3(0.01f), 0.05f}});
            for (int macro = 0; macro < 8; ++macro) solver.Step(1.0f / 120.0f);
            const auto& solved = solver.particles();
            const glm::vec3 midpoint = (solved[0].position + solved[1].position) * 0.5f;
            check("selftest: cloth edge cannot bridge capsule",
                  !ClothVsCapsule(midpoint, Capsule{glm::vec3(-0.01f), glm::vec3(0.01f), 0.05f},
                                  0.003f).hit);
        }
        {
            ClothSolver solver;
            std::vector<ClothParticle> particles(441);
            for (int y = 0; y < 21; ++y) for (int x = 0; x < 21; ++x) {
                auto& p = particles[static_cast<std::size_t>(y * 21 + x)];
                p.rest = p.position = p.previous = glm::vec3(x * 0.02f, 1.0f - y * 0.02f, 0.0f);
            }
            std::vector<ClothDistanceConstraint> constraints;
            for (int y = 0; y < 21; ++y) for (int x = 0; x < 21; ++x) {
                int i = y * 21 + x;
                if (x < 20) constraints.push_back({i, i + 1, 0.02f, ClothConstraintKind::Structural});
                if (y < 20) constraints.push_back({i, i + 21, 0.02f, ClothConstraintKind::Structural});
            }
            solver.Initialize(std::move(particles), std::move(constraints), {});
            std::vector<std::uint32_t> pins;
            std::vector<glm::vec3> targets;
            for (int x = 0; x < 21; ++x) { pins.push_back(static_cast<std::uint32_t>(x)); targets.emplace_back(x * 0.02f, 1.0f, 0.0f); }
            solver.SetPinned(pins, targets);
            solver.Reset();
            solver.SetPinned(pins, targets);
            solver.Settle(600);
            float low = 1e9f;
            for (const auto& p : solver.particles()) low = std::min(low, p.position.y);
            std::fprintf(stderr, "[cloth-grid-test] low=%.4f errors=%d\n", low, solver.stats().constraintError);
            check("selftest: hanging grid stays near rest", low > 0.45f);
        }
        {
            const auto makeCloth = [] {
                std::vector<ClothParticle> particles(25);
                for (int y = 0; y < 5; ++y) {
                    for (int x = 0; x < 5; ++x) {
                        const int i = y * 5 + x;
                        particles[static_cast<std::size_t>(i)].rest =
                            particles[static_cast<std::size_t>(i)].position =
                            particles[static_cast<std::size_t>(i)].previous = glm::vec3(x * 0.1f, 1.0f, y * 0.1f);
                    }
                }
                std::vector<ClothDistanceConstraint> constraints;
                for (int y = 0; y < 5; ++y) {
                    for (int x = 0; x < 5; ++x) {
                        const int i = y * 5 + x;
                        if (x < 4) constraints.push_back({i, i + 1, 0.1f, ClothConstraintKind::Structural});
                        if (y < 4) constraints.push_back({i, i + 5, 0.1f, ClothConstraintKind::Structural});
                    }
                }
                return std::make_pair(std::move(particles), std::move(constraints));
            };
            ClothSolver a;
            ClothSolver b;
            auto [pa, ca] = makeCloth();
            auto [pb, cb] = makeCloth();
            a.Initialize(std::move(pa), std::move(ca), {});
            b.Initialize(std::move(pb), std::move(cb), {});
            a.SetPinned({0, 4}, {glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.4f, 1.0f, 0.0f)});
            b.SetPinned({0, 4}, {glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.4f, 1.0f, 0.0f)});
            for (int i = 0; i < 120; ++i) {
                const float dt = (i % 3 == 0) ? 1.0f / 50.0f : ((i % 3 == 1) ? 1.0f / 60.0f : 1.0f / 90.0f);
                a.Step(dt);
                b.Step(dt);
            }
            bool same = a.stats().contacts == b.stats().contacts &&
                        a.stats().selfContacts == b.stats().selfContacts &&
                        a.stats().constraintError == b.stats().constraintError &&
                        a.accumulator() == b.accumulator();
            for (std::size_t i = 0; i < a.particles().size() && same; ++i) {
                same = SameBits(a.particles()[i].position, b.particles()[i].position) &&
                       SameBits(a.particles()[i].previous, b.particles()[i].previous) &&
                       SameBits(a.particles()[i].velocity, b.particles()[i].velocity);
            }
            check("selftest: deterministic same-input steps", same);
        }
    } catch (const std::exception&) {
        return "selftest: unexpected standard exception\n";
    } catch (...) {
        return "selftest: unexpected exception\n";
    }
    return fail;
}

} // namespace gldx
