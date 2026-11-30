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

} // namespace anim
