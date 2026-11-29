// The per-frame loop, lifted out of `main()`.
//
// Why this exists: this lambda used to be ~1010 lines inside `main()`, capturing 17
// locals by reference. That made "what does a frame depend on" unanswerable without
// reading all of it, and every new probe wanted to add one more capture. The move is
// deliberately mechanical: the body text below is byte-identical to what was in the
// lambda, and the locals are re-bound as references at the top. A reviewer can check
// the refactor by comparing the two texts, not by auditing 1000 lines of logic.
//
// NOTE: names gldx types, so include AFTER `import gldx;`.
#pragma once

#include <expected>
#include <future>
#include <string>

#include "Character.h"
#include "HudPass.h"
#include "View.h"

namespace anim {

/**
 * Everything a frame needs, as one struct.
 *
 * References/pointers rather than values: these objects are owned by `main()` and
 * must outlive every frame. The few bits of real per-demo state that a frame mutates
 * (`firstFrame`, the scripted-press latches) live here too, because they are frame
 * state, not `main()` state - before this struct they were locals captured by the
 * lambda, which is the same thing with fewer words.
 */
struct FrameContext {
    std::future<std::expected<gldx::LoadedSkinnedModelData, std::string>>* load = nullptr;
    Character*    character = nullptr;
    View*         view = nullptr;
    gldx::win::Window* window = nullptr;
    gldx::Renderer*    renderer = nullptr;
    gldx::Camera*      camera = nullptr;
    gldx::SpriteBatch* sprite = nullptr;
    gldx::Font*        font = nullptr;
    gldx::Texture2D*   white = nullptr;

    // `--on trace` action name; empty when the trace table is off.
    const std::string* traceAction = nullptr;

    // Scripted key presses (see GLDX_PRESS_AT / GLDX_PRESS_AT2).
    double pressAt = -1.0;
    int    pressKey = -1;
    double press2At = -1.0;
    int    press2Key = -1;

    // Frame state.
    bool pressDone = false;
    bool press2Done = false;
    bool firstFrame = true;
};

/** Run one frame: pose -> secondary motion -> skinning -> render. */
void RunFrame(FrameContext& ctx, const gldx::win::FrameInfo& info);

}  // namespace anim
