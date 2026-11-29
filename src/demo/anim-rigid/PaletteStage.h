// Skinning, ground contact, and the "sit the character on the floor" pass.
//
// Split out of the frame loop because it is the one stage that mixes three things
// that must happen in a fixed order and all operate on the SAME data (`character.palette`):
//
//   1. fold the body down for crouch/sit (rotating knees cannot lower a pelvis on an
//      MMD rig, where `下半身` and `上半身` are siblings under `腰`);
//   2. skin into the palette;
//   3. solve ground contact and then move the palette itself so the lowest vertex sits
//      on the floor. Measuring a different copy of the palette than the one uploaded is
//      how the panel came to say `sole 0.000` while the character hovered.
//
// It reads only `(Character, View, RiggedModel, clipSeconds)` and writes only into
// `character.pose/palette` and two `View` fields, so it is safe to call as a stage.
//
// NOTE: names gldx types, so include AFTER `import gldx;`.
#pragma once

#include "Character.h"
#include "View.h"

namespace anim {

/**
 * Lower the body for folded poses, skin it, then plant it on the ground.
 *
 * @param clipSeconds time within the current action (NOT the absolute clock - the
 *                    jump/run arcs are clip-time functions; see VerticalShiftFor).
 */
void BuildGroundPalette(Character& character, View& view, const gldx::RiggedModel& model,
                        float clipSeconds);

}  // namespace anim
