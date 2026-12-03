#ifndef GLDX_ANIM_CLOTHSOLVER_H
#define GLDX_ANIM_CLOTHSOLVER_H

#include <glm/glm.hpp>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "gldx/anim/ClothProxy.h"

namespace gldx {

struct ClothParticle {
    glm::vec3 position{0.0f};
    glm::vec3 previous{0.0f};
    glm::vec3 velocity{0.0f};
    glm::vec3 rest{0.0f};
    float invMass = 1.0f;
};

enum class ClothConstraintKind { Structural, Shear, Bend };

struct ClothDistanceConstraint {
    int a = 0;
    int b = 0;
    float restLength = 0.0f;
    ClothConstraintKind kind = ClothConstraintKind::Structural;
};

struct ClothParams {
    float fixedDt = 1.0f / 120.0f;
    float gravity = -9.81f;
    int substeps = 2;
    int iterations = 7;
    float structuralStiffness = 1.0f;
    float shearStiffness = 0.65f;
    float bendStiffness = 0.12f;
    float damping = 0.985f;
    float thickness = 0.003f;
    float friction = 0.35f;
    // Per-substep cap on collision correction. Deep initial penetration (a bent-leg
    // pose vs. the standing rest cone) must resolve as gradual pressure; an unclamped
    // full-depth push teleports particles into a crumpled local minimum.
    float maxCollisionPush = 0.02f;
    bool selfCollision = true;
    int selfCollisionEvery = 2;
    // Cloth-vs-cloth separation radius, INDEPENDENT of `thickness`.
    //
    // `thickness` is the padding between cloth and the BODY colliders; using it as the
    // self-collision distance conflates two different numbers. On a layered costume the
    // inter-layer gap (~10-12 mm) is several times the cloth's own thickness, so at
    // 2*thickness = 6 mm the broadphase never even offers a layer pair (measured `self=0`
    // while the outer skirt visibly passed through the inner one). 0 keeps the old
    // behaviour (2*thickness) for callers that do not care.
    float selfCollisionReach = 0.0f;
};

struct ClothSolverStats {
    int contacts = 0;
    int selfContacts = 0;
    float maxPenetration = 0.0f;
    float p95Penetration = 0.0f;
    float unresolved = 0.0f;
    int constraintError = 0;
};

class ClothSolver {
public:
    void Initialize(std::vector<ClothParticle> particles,
                    std::vector<ClothDistanceConstraint> constraints,
                    std::vector<std::uint32_t> triangles, ClothParams params = {});
    void Reset();
    void SetPinned(std::vector<std::uint32_t> indices, const std::vector<glm::vec3>& targets);
    void SetColliders(const std::vector<Capsule>& capsules,
                      const std::vector<OrientedBox>& boxes = {});
    /**
     * 身体轴（髋的位置，世界空间）。带 `Capsule::pullInward` 的碰撞体把布料朝这里推。
     *
     * 每帧调用：这个点跟着角色移动。没设置时带标记的胶囊退化为普通径向推出——宁可不动，
     * 也不要朝世界原点收。
     */
    void SetPullCenter(const glm::vec3& center) noexcept {
        pullCenter_ = center;
        pullCenterValid_ = true;
    }
    // Soft per-particle pull toward authored shape (rest offsets carried by the root
    // bone). Without it a waist-pinned cone collapses into a curtain under gravity:
    // distance constraints fix lengths, not the flare angle.
    void SetShapeTargets(std::vector<glm::vec3> targets, float stiffness);
    void Step(float frameDt);
    void Settle(int maxMacroSteps = 600);

    /**
     * 直接把一组偏移加到粒子上（每帧调用，不累积）。
     *
     * 给"按裙片让位"这类**骨骼级**响应留的入口：XPBD 的接触投影是逐粒子的，没有"片"
     * 的概念，而服装的回避恰恰要按片来（撞哪片动哪片）。偏移在 Step/Settle 之后施加，
     * 下一帧的距离约束会把它松弛掉，所以它是"让位"而不是"撕开"。
     *
     * @param offsets 与 particles() 等长；只对 invMass > 0 的粒子生效。
     */
    void OffsetParticles(const std::vector<glm::vec3>& offsets);

    /** 某个碰撞体本帧中点的位移（米）。没有历史时为 0。 */
    [[nodiscard]] glm::vec3 capsuleSweep(std::size_t index) const noexcept {
        return index < capsuleBounds_.size() ? capsuleBounds_[index].sweep : glm::vec3(0.0f);
    }

    [[nodiscard]] const std::vector<ClothParticle>& particles() const noexcept;
    [[nodiscard]] const std::vector<std::array<std::uint32_t, 3>>& triangles() const noexcept {
        return triangles_;
    }
    [[nodiscard]] const std::vector<ClothDistanceConstraint>& constraints() const noexcept;
    [[nodiscard]] const ClothSolverStats& stats() const noexcept;
    [[nodiscard]] float accumulator() const noexcept;

    // Diagnostics for the self-collision workload. The broadphase rebuilds every
    // `selfCollisionEvery` macro steps and the pair list is what `ProjectSelfCollisions`
    // walks 10 times per macro step, so this number IS the cost of that stage: a pair
    // count that grows frame over frame means the cloth is collapsing into a few cells
    // (each cell contributes its whole bucket squared), which shows up as a frame time
    // that climbs with no change in the code path.
    [[nodiscard]] std::size_t selfPairCount() const noexcept { return selfPairs_.size(); }
    [[nodiscard]] std::size_t capsuleCount() const noexcept { return capsules_.size(); }
    [[nodiscard]] std::size_t colliderCellCount() const noexcept { return broadphase_.size(); }

    [[nodiscard]] static std::string SelfTest();

private:
    using Cell = std::array<std::int32_t, 3>;
    using Edge = std::array<std::uint32_t, 2>;

    void SanitizeParams();
    void BuildTopology();
    void EnforcePins();
    void Integrate(float dt);
    void ProjectDistances(float dt);
    void ApplyShapeTargets();
    void ProjectCapsules();
    void ProjectEdgeCapsules();
    void RecordPenetration(float depth);
    void ProjectSelfCollisions();
    void RebuildBroadphase();
    void FinishVelocities(float dt);
    void MacroStep();
    void MeasureStats();
    void ClearContacts();
    [[nodiscard]] glm::vec3 FallbackNormal(std::size_t index, const Capsule& capsule) const;
    [[nodiscard]] static bool Finite(const glm::vec3& value) noexcept;
    [[nodiscard]] static bool Finite(float value) noexcept { return std::isfinite(value); }

    std::vector<ClothParticle> particles_;
    std::vector<ClothDistanceConstraint> constraints_;
    std::vector<std::array<std::uint32_t, 3>> triangles_;
    std::vector<float> lambdas_;
    std::vector<std::vector<std::uint32_t>> adjacent_;
    std::vector<Edge> excludedEdges_;
    std::vector<glm::vec3> pinTargets_;
    std::vector<Capsule> capsules_;
    std::vector<OrientedBox> boxes_;
    glm::vec3 pullCenter_{0.0f};
    bool pullCenterValid_ = false;
    // Per-capsule AABB (segment endpoints expanded by reach), refreshed in SetColliders.
    //
    // Every particle tests every capsule on every solver iteration, and every structural
    // edge does the same for the edge bridging pass -- so `min(a,b) - reach` and
    // `max(a,b) + reach` were being recomputed millions of times per frame for numbers
    // that only change when the collider set does. Caching them is behaviour-identical.
    struct CapsuleBounds {
        glm::vec3 lo{0.0f};
        glm::vec3 hi{0.0f};
        glm::vec3 sweep{0.0f};   // this frame's motion of the capsule's midpoint
        float reach = 0.0f;
    };
    std::vector<CapsuleBounds> capsuleBounds_;
    std::vector<glm::vec3> capsulePrevMid_;
    std::vector<glm::vec3> shapeTargets_;
    float shapeStiffness_ = 0.0f;
    std::map<Cell, std::vector<std::uint32_t>> broadphase_;
    std::vector<Edge> selfPairs_;
    std::vector<float> penetrations_;
    ClothParams params_;
    ClothSolverStats stats_;
    float accumulator_ = 0.0f;
    std::uint64_t macroSteps_ = 0;
    bool recordContacts_ = false;
};

} // namespace gldx

#endif // GLDX_ANIM_CLOTHSOLVER_H
