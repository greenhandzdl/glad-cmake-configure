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
    // Soft per-particle pull toward authored shape (rest offsets carried by the root
    // bone). Without it a waist-pinned cone collapses into a curtain under gravity:
    // distance constraints fix lengths, not the flare angle.
    void SetShapeTargets(std::vector<glm::vec3> targets, float stiffness);
    void Step(float frameDt);
    void Settle(int maxMacroSteps = 600);

    [[nodiscard]] const std::vector<ClothParticle>& particles() const noexcept;
    [[nodiscard]] const std::vector<ClothDistanceConstraint>& constraints() const noexcept;
    [[nodiscard]] const ClothSolverStats& stats() const noexcept;
    [[nodiscard]] float accumulator() const noexcept;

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
