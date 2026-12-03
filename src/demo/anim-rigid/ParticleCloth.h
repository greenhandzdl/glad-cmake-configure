#pragma once

#include <cstdint>
#include <memory>
#include <vector>

#include <glm/glm.hpp>

#include "Character.h"

namespace anim {

void ExtractParticleCloth(Character& character, gldx::LoadedSkinnedModelData& data,
                          bool enableParticleCloth);
gldx::ClothProxySet PosedSleeveProxies(const Character& character, const gldx::RiggedModel& model,
                                      const std::vector<glm::mat4>& world);
void RunParticleCloth(Character& character, View& view, const gldx::RiggedModel& model,
                      float frameDt);

/**
 * Does the PARTICLE solver own the skirt for this action?
 *
 * Measured split: standing / walking / running look right under the particle solver, but the
 * three FOLDED poses (crouch, crouchwalk, sit) collapse it into a narrow vertical tube --
 * same camera, same frame, `--cloth legacy` drapes those poses correctly. The cause is the
 * folded legs pushing the cloth inward while the shape target still pulls every particle
 * toward the standing cone, so the two squeeze the skirt into a column.
 *
 * Both mechanisms already exist; this turns "one global switch" into "which pose is this".
 */
[[nodiscard]] bool ParticleClothActive(const View& view);

/** Per-frame reconstruction and collision metrics, emitted by GLDX_HANDPEN/CLOTHDBG. */
struct ClothDrawMetrics {
    std::size_t armHitsBefore = 0;
    std::size_t armHitsAfter = 0;
    float worstArmHitBefore = 0.0f;
    float worstArmHitAfter = 0.0f;
    float displacementRoughnessBefore = 0.0f;
    float displacementRoughnessAfter = 0.0f;
    float maxArmCorrection = 0.0f;
    // Mean displacement over CORRECTED vertices only: max alone hides whether one outlier
    // vertex is being flung while the rest move a millimetre, and a large mean means the
    // silhouette itself is being pushed (which is a visible dent, not a fix).
    float meanArmCorrection = 0.0f;
    // Neighbour deviation of the FINAL positions. The tent over a glove is expected; a
    // torn/spiky surface is not, and this is the number that tells them apart.
    float surfaceRoughness = 0.0f;
};

/**
 * Rebuild the cloth meshes as skin + smoothed secondary displacement, then resolve arm
 * contacts on the RENDER vertices (not merely on the coarse particles).
 *
 * This is the final geometry guarantee: no render vertex is left inside an arm capsule.
 * The projection is local, continuous across the position-welded surface, and points toward
 * the thigh side of the arm, so the glove stays outside the fabric without changing the pose
 * or the draw order. It is a pure function of the current frame, hence frozen A/A-safe.
 */
ClothDrawMetrics RebuildClothVertices(Character& character, const gldx::RiggedModel& model,
                                      const std::vector<glm::mat4>& world,
                                      const gldx::ClothProxySet& bodyColliders,
                                      const std::vector<gldx::Capsule>& armCapsules,
                                      bool useParticleDisplacement);

} // namespace anim
