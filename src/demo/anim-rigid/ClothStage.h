// Secondary motion: the cloth/hair/tail chains, and the frozen settle.
//
// Split out of the frame loop because it is the ONLY stage that carries state across
// frames (the solver integrates a spring from the previous frame's angular velocity),
// which makes it the only place `--freeze-at` can break A/A byte equality. Keeping the
// two mutually exclusive paths - "advance at the fixed step while the clock runs" and
// "settle ONCE into the frozen pose" - in one function is what makes it possible to
// see that they share no state and cannot both run.
//
// NOTE: names gldx types, so include AFTER `import gldx;`.
#pragma once

#include "Character.h"
#include "View.h"

namespace anim {

/**
 * Advance (or settle) every secondary-motion chain for this frame.
 *
 * @param model     the rig the chains belong to
 * @param frameDt   real seconds since the previous frame (`FrameInfo::dt`), clamped
 *                  inside: the first frame after the model loads blocks for seconds
 *                  and integrating a spring over that would fling every chain
 * @param now       wall-clock seconds since launch (`FrameInfo::time`); the settle
 *                  gate needs it because "the clock has actually stopped" is not the
 *                  same condition as "--freeze-at was passed"
 */
void RunSecondaryMotion(Character& character, View& view, const gldx::RiggedModel& model,
                        float frameDt, double now);

}  // namespace anim
