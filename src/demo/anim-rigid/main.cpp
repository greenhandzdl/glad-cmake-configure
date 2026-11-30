/**
 * @file main.cpp
 * @brief anim-rigid - a rigged FBX, skinned on the GPU, walking forever.
 *
 * What is left in this file after the engine grew its animation surface: the
 * *gait*. Import, the semantic rig classification, the world-axis pose algebra,
 * the ground solve and the Stage-B upload all live in gldx now (RigProfile, Pose,
 * GroundContact, RiggedModel), because none of them are specific to walking -
 * every rigged demo needs the same four things and would otherwise re-derive
 * them, including the three that fail silently (see RiggedModel.h).
 *
 * What is genuinely a demo, and therefore stays here:
 *   - the tuning values handed to the engine's walk source (GaitTuning is now an
 *     alias of gldx::WalkTuning), and the LegAt table `report` prints,
 *   - the treadmill, so the character walks in place and the only thing moving
 *     is the gait,
 *   - the shaders (single sun, no IBL/shadow: the small material this scene can
 *     actually back - see Shaders.h).
 *
 * The asset has a skeleton and skin weights but **no animation clips at all**
 * (17 skinned meshes, 23 bones, zero `AnimationStack`s). So the walking is
 * authored here, procedurally, from the rig's own rest pose: nothing is played
 * back, the pose is a pure function of the clock. That is also why `--freeze-at`
 * frames are reproducible - the gait reads `min(time, freezeAt)` instead of
 * accumulating a dt, so two runs with the same switches draw the same pixels.
 *
 * Three pieces make the skinning work, and each of them is a place this can go
 * silently wrong, so they are worth naming before the code:
 *
 *  1. Space. Assimp hands back the FBX's vertices in each mesh node's local
 *     space, but the cluster bind matrices in bind/scene space. The FBX here is
 *     authored Z-up with the Y-up conversion parked on the mesh nodes, so
 *     `ModelLoader::LoadSkinned` bakes that node transform into the vertices.
 *     Without it the skeleton stands at 90 degrees to its own skin.
 *  2. Rest pose. The skeleton's rest locals are derived from the inverse-bind
 *     matrices, not from the file's node transforms (the two disagree on this
 *     asset - see Skeleton.h). With an empty pose every palette entry equals the
 *     root transform, i.e. the mesh draws as its bind pose by construction.
 *  3. Axes. A walk cycle is authored as rotations about *world* axes (swing the
 *     thigh about the lateral axis). Each bone's own axes come from the rig, so
 *     `PoseRotation()` converts the world axis into that bone's local frame with
 *     its rest world matrix. Nothing about "which axis is lateral" is hardcoded:
 *     it is measured from the rig's bone positions at load time (RigProfile).
 *
 * The character walks in place on a scrolling floor (a treadmill). A treadmill
 * instead of a moving character keeps the framing fixed and makes the walk
 * cycle the only thing changing, which is what this demo is about.
 *
 * Controls: W walk on/off, G floor on/off, F wireframe, H HUD, drag orbits,
 * wheel zooms, Esc quits.
 *
 * Features (all via `--on`/`--off a,b`: `--walk` is an unknown argument, not a
 * switch): hud, walk, ground, wireframe, maps, normalmap, report. `report`
 * prints a 16 row gait table to stderr - the one thing the HUD cannot show,
 * since it is about angles over a whole cycle rather than about this frame.
 *
 * Options: model, speed, fov, yaw, pitch, distance, freeze-at, target-y.
 * `--target-y` moves the orbit centre (default 0.92 m, roughly the sternum) and
 * is what makes the arm/hand clearance shots possible at all.
 *
 * The four embedded maps, the arm chain and the ground solve are each reported
 * on stderr / in the HUD rather than left to "it looks right": `textures: ...`
 * says whether the FBX really carried the maps, the HUD says how many draws the
 * character costs and how many millimetres the ground solve moved the pelvis,
 * and `--on report` dumps the gait. Every claim in the report was measured with
 * those three, not eyeballed.
 *
 * Snapshot discipline (the one thing that silently ruins an A/B here):
 * `GLDX_SNAPSHOT_AT` must be LATER than `--freeze-at`, not equal to it. With the
 * same value the hook fires on a frame where the clock is still running, and two
 * runs of the identical command line differ - which reads like a nondeterministic
 * renderer rather than a framing mistake.
 */

#include "gldx/core/Platform.h"

// Global-module headers first, then the three imports (AGENTS.md invariant 7):
// re-parsing glm/std after `import gldx;` is what makes MSVC answer with C2011
// redefinitions, and clang shows nothing at all.
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <cstddef>
#include <utility>

import gldx;
import gldxwin;
import gldxcli;

#include "MmdNaming.h"
#include "Tunings.h"
#include "Character.h"
#include "Probes.h"
#include "AssetBorrow.h"
#include "HudPass.h"
#include "Setup.h"
#include "FrameLoop.h"
#include "SkinPass.h"
#include "Scene.h"
#include "View.h"

#include "Shaders.h"

using anim::Action;
using anim::AcesFilm;
using anim::Character;
using anim::DisplayColor;
using anim::Clamp01;
using anim::Ease01;
using anim::GaitTuning;
using anim::Segment01;
using anim::SkinPass;
using anim::UploadCharacter;
using anim::WalkHudPass;
using anim::BorrowMaterialMaps;
using anim::MakeSolidDesc;
using anim::kBounceColor;
using anim::ProbeHairTip;
using anim::ProbeLimbsAndHands;
using anim::ProbePenetration;
using anim::ProbeSkirtSymmetry;
using anim::ProbeSkirtTrace;
using anim::ProbeTwistCheck;
using anim::kGroundColor;
using anim::kPi;
using anim::kSkyColor;
using anim::kSunColor;
using anim::kSunDir;
using anim::kSunIntensity;
using anim::LegAngles;
using anim::LegAt;
using anim::NamingChannel;
using anim::View;

namespace {

// The GLSL declares `uniform mat4 uBones[N]` because a uniform array needs a
// literal size. Pinning the engine's number to it here means a rig that outgrows
// the shader fails the build instead of indexing past the end of the array.
static_assert(gldx::kMaxBonePalette == 254, "uBones[N] in Shaders.h must match gldx::kMaxBonePalette");

// The asset this demo is built around: SKINNED, textured, and named in a family the
// demo overrides (MMD/PMX), which is what makes the naming channel testable by just
// running the binary. It also carries the optional skirt/hair chains.
//
// `demo_should_be_ignored.fbx` used to be the default, but it is a placement slot that
// the repo deliberately does NOT ship, so `./output/anim-rigid` with no arguments used
// to open on a load error - and every HUD line then read as "nothing works" rather
// than "no model". A default that only works when the user passes --model is not a
// default.
constexpr const char* kDefaultModel = "src/assets/models/aigei/Lamy_Idol_Mark2_1.0.pmx";

// ---------------------------------------------------------------------------
// The gait. This is the part that is actually this demo's - everything it reads
// comes from the engine's RigProfile (which bone, which axis) and writes into an
// engine Pose. Keeping the numbers together is what makes the walk tunable
// without touching the plumbing around it.
// ---------------------------------------------------------------------------
// The demo used to keep its own copy of every one of these numbers. They now live
// in the engine (WalkTuning), because the curve SHAPE is general humanoid knowledge
// even though these particular VALUES were tuned on this asset. Aliasing rather
// than copying is the point: two structs with the same fields would drift the day
// someone adds one to the engine.


// A clamp, an ease and a segment ramp - the three primitives the curves below
// are built from. Naming them keeps the gait readable as a gait instead of as
// arithmetic.

// ---------------------------------------------------------------------------
// The one place that decides where the character sits vertically, for one action at
// one time. Both the frame loop and the report tables call these, so the numbers the
// panel prints are the numbers the picture is made of. That is not a nicety: the
// report used to measure the pose *before* the ground solve, and it claimed a crouch
// 35 cm lower than the one on screen (0.999 m reported, 1.208 m rendered), which sent
// the previous tuning round chasing a number that no pixel could ever agree with.
// ---------------------------------------------------------------------------

// How much ground contact to apply: 1 = fully grounded, 0 = fully airborne.
//
// A jump is a boolean because it has one clearly defined flight arc; a run is a
// continuous weight because it has two short flights per cycle and a boolean would
// snap the pelvis on the boundary frame.
// Lowest skinned vertex of the character, in metres, from the decimated mesh copy.
//
// `feetOnly` restricts it to vertices weighted to the feet - right for a standing pose,
// wrong for a seated one whose support is the skirt.
[[nodiscard]] float LowestSkinnedY(const Character& c, const gldx::RiggedModel& model,
                                   bool feetOnly) {
    if (c.probeVerts.empty() || c.palette.empty()) return std::numeric_limits<float>::quiet_NaN();
    const int fL = c.rig.foot[gldx::kRigLeft], fR = c.rig.foot[gldx::kRigRight];
    const int tL = c.rig.toe[gldx::kRigLeft], tR = c.rig.toe[gldx::kRigRight];
    // Bones whose skin is allowed to define "the floor" for this pose.
    //
    // Measuring EVERY vertex is wrong for a seated pose: the hair and the tail hang
    // below the hips, so the character gets dragged down until a braid touches the
    // ground - measured, that buried it to the waist. The seat is the hips and the
    // skirt panels; those are the things that would actually rest on a floor.
    std::vector<int> allowed;
    if (feetOnly) {
        allowed = {fL, fR, tL, tR};
    } else if (c.rig.hips >= 0) {
        allowed = {c.rig.hips, c.rig.spine, c.rig.chest};
        for (int k = 0; k < c.rig.chains[static_cast<int>(gldx::RigChainKind::Skirt)].count; ++k)
            allowed.push_back(c.rig.chains[static_cast<int>(gldx::RigChainKind::Skirt)].bones[k]);
    }

    float low = 1.0e9f;
    for (const gldx::SkinnedVertex& v : c.probeVerts) {
        if (!allowed.empty()) {
            bool onFoot = false;
            for (int i = 0; i < 4; ++i) {
                if (v.boneWeight[i] <= 0.0f) continue;
                const int bi = static_cast<int>(v.boneIndex[i]);
                if (std::find(allowed.begin(), allowed.end(), bi) != allowed.end()) { onFoot = true; break; }
            }
            if (!onFoot) continue;
        }
        glm::vec4 q(0.0f);
        for (int i = 0; i < 4; ++i) {
            if (v.boneWeight[i] <= 0.0f) continue;
            const std::size_t bi = v.boneIndex[i];
            if (bi < c.palette.size())
                q += v.boneWeight[i] * (c.palette[bi] * glm::vec4(v.position, 1.0f));
        }
        low = std::min(low, q.y);
    }
    return low;
}


//
// While grounded the solve IS the answer: it puts the lowest sole on the floor and
// the pelvis height falls out of the leg angles. While airborne it means nothing -
// the soles are not supposed to be on the floor - so the flight height is measured
// from `restLift` (where straight legs stand) plus the source's own arc. The jump's
// take-off and touch-down frames are authored with straight legs, i.e. the rest pose,
// so at those two instants `restLift + 0 == solvedLift` and the branches meet with no
// visible step; that is the whole reason the arc is applied here and not inside the
// pose (the pose is in rig units, the arc is in metres).

}  // namespace

int main(int argc, char** argv) {
    const gldx::cli::Flags flags(argc, argv, {"hud", "walk", "ground", "wireframe", "maps", "normalmap", "report", "trace", "allparts", "twoside"},
                                 {"model", "speed", "fov", "yaw", "pitch", "distance", "freeze-at",
                                  "target-y", "action", "naming", "hide-mat", "only-mat", "cloth"},
                                 "anim-rigid");
    // ---- 碰撞几何层的已知答案自检（`GLDX_COLLTEST=1`） ----
    //
    // 纯数学、不需要 GL/窗口，所以放在建窗之前：CI 上也能跑，失败会当场点名是哪一条。
    if (std::getenv("GLDX_COLLTEST")) {
        const std::string fail = gldx::ClothCollisionSelfTest() +
                                 gldx::ClothProxySelfTest() +
                                 gldx::ClothSolver::SelfTest();
        if (fail.empty()) {
            std::fprintf(stderr, "[colltest] all cases passed\n");
        } else {
            std::fprintf(stderr, "[colltest] FAILED:\n%s", fail.c_str());
            return 1;
        }
    }

    if (flags.wantsHelp()) {
        flags.printUsage();
        return 0;
    }

    View view;
    view.walk      = flags.on("walk", true);
    view.ground    = flags.on("ground", true);
    view.wireframe = flags.on("wireframe", false);
    view.twoSided  = flags.on("twoside", false);
    view.maps      = flags.on("maps", true);
    view.normalMap = flags.on("normalmap", true);
    view.showHud   = flags.on("hud", true);
    view.allParts  = flags.on("allparts", false);
    view.report    = flags.on("report", false);
    view.trace     = flags.on("trace", false);
    view.speed     = flags.real("speed", view.speed, 0.2f, 6.0f);
    view.fov       = flags.real("fov", view.fov, 15.0f, 100.0f);
    view.hideMaterial = flags.integer("hide-mat", -1);
    view.onlyMaterial = flags.integer("only-mat", -1);
    view.orbit.settings().yaw =
        flags.real("yaw", view.orbit.settings().yaw);
    view.orbit.settings().pitch =
        flags.real("pitch", view.orbit.settings().pitch, -1.45f, 1.45f);
    view.orbit.settings().distance =
        flags.real("distance", view.orbit.settings().distance, 0.8f, 30.0f);
    view.freezeAt  = flags.real("freeze-at", 0.0f, 0.0f, 1.0e6f);
    view.orbit.settings().target.y =
        flags.real("target-y", view.orbit.settings().target.y, 0.0f, 3.0f);

    // Which action to play. Exists so the non-walk actions can be verified without
    // a keyboard: the number keys are unreachable from a `--quit-after` run, and a
    // switch that can only be exercised by a human is a switch nobody regression
    // tests. Unknown names are ignored (the demo keeps walking) rather than fatal -
    // this is a demo, and a typo should not stop the window from opening.
    {
        const std::string action = flags.string("action", "walk");

        if (action == "idle")        view.Request(Action::Idle, 0.0);
        else if (action == "walk")   view.Request(Action::Walk, 0.0);
        else if (action == "run")    view.Request(Action::Run, 0.0);
        else if (action == "crouch") view.Request(Action::Crouch, 0.0);
        else if (action == "crouchwalk") view.Request(Action::CrouchWalk, 0.0);
        else if (action == "attack") view.Request(Action::Attack, 0.0);
        else if (action == "jump")   view.Request(Action::Jump, 0.0);
        else if (action == "sit")    view.Request(Action::Sit, 0.0);
        else if (action == "swim")   view.Request(Action::Swim, 0.0);
        else {
            std::fprintf(stderr, "[anim-rigid] unknown --action '%s'; using walk "
                                 "(known: idle, walk, run, crouch, crouchwalk, attack, jump, sit, swim)\n",
                         action.c_str());
        }
    }
    const std::string clothMode = flags.string("cloth", "particle");
    if (clothMode != "legacy" && clothMode != "particle") {
        std::fprintf(stderr, "[anim-rigid] unknown --cloth '%s'; using particle (known: legacy, particle)\n",
                     clothMode.c_str());
    }
    const std::string modelPath = flags.string("model", kDefaultModel);

    gldx::win::WindowDesc desc;
    desc.width  = 1280;
    desc.height = 760;
    desc.title  = "gldx demo - anim-rigid (skinned FBX + procedural walk)";
    gldx::win::Window window(desc);
    if (!window.Ok()) return 1;

    gldx::RenderContext::MarkAsRenderThread();

    gldx::Renderer renderer;
    renderer.Init();

    Character character;
    character.particleClothRequested = clothMode == "particle";

    // Stage A on a worker thread; the future is drained inside the frame loop so
    // a 30 MB parse never stalls the first frames (the window is already up).
    std::future<std::expected<gldx::LoadedSkinnedModelData, std::string>> load =
        std::async(std::launch::async, [modelPath] {
            // Parse through the on-disk cache. A 12 MB FBX with 800k vertices spends
            // 55 s inside assimp's FBX reader, and that cost is paid EVERY launch;
            // with the cache a second run reads our own structure instead. The cache
            // keys on the file's size+mtime and a format version, so editing the model
            // (or the layout) silently re-parses rather than serving stale data.
            gldx::ModelCacheOptions cache;
            const char* noCache = std::getenv("GLDX_NO_MODEL_CACHE");
            cache.enabled = (noCache == nullptr || *noCache == '\0');
            auto parsed = gldx::LoadSkinnedThroughCache(
                modelPath, cache,
                [modelPath] { return gldx::ModelLoader::LoadSkinned(modelPath); });
            BorrowMaterialMaps(modelPath, *parsed);
            return parsed;
        });

    auto skinPass = std::make_unique<SkinPass>(character, view);
    auto hudPass  = std::make_unique<WalkHudPass>(character, view);
    WalkHudPass* hudRaw = hudPass.get();
    hudRaw->hud.SetVisible(view.showHud);
    renderer.AddPass(std::move(skinPass));
    renderer.AddPass(std::move(hudPass));

    gldx::Camera camera;
    camera.SetPerspective(view.fov, 1.0f, 0.05f, 200.0f);

    gldx::SpriteBatch sprite;
    if (!sprite.Init()) std::fprintf(stderr, "[anim-rigid] SpriteBatch init failed; no HUD text\n");
    gldx::Font font;
    if (auto loaded = font.LoadSystem(48.0f); !loaded) {
        std::fprintf(stderr, "[anim-rigid] font: %s (HUD will be empty)\n", loaded.error().c_str());
    }
    gldx::Texture2D white;
    white.Upload(MakeSolidDesc());

    // The three dummies the character draws with when the file has no such map now
    // live inside RiggedModel (fallbackAlbedo/Normal/Scalar). They are the reason
    // a shader with an unbacked sampler cannot silently drop this draw on Apple.

    // Input goes through the gldxwin surface only (GLFW's user pointer belongs to
    // that library). A drag orbits, the wheel scales the distance.
    window.OnCursor([&view](gldx::win::Window&, gldx::win::Vec2d pos) {
        // `GLDX_INPUT=1`: prove the event actually arrives. "The drag does nothing" has
        // three very different causes (no events / events ignored / camera not applied)
        // and reading the code cannot tell them apart. The synthetic-drag probe
        // (`GLDX_SIM_DRAG`) already proved the last one is fine, so this separates the
        // first two.
        if (std::getenv("GLDX_INPUT") && view.dragging) {
            static int n = 0;
            if (n++ % 10 == 0)
                std::fprintf(stderr, "[input] cursor pos=(%.1f,%.1f) dragging=1\n",
                             (double)pos.x, (double)pos.y);
        }
        if (!view.dragging) return;
        view.orbit.Drag(glm::vec2(static_cast<float>(pos.x - view.lastX),
                                  static_cast<float>(pos.y - view.lastY)));
        view.lastX = pos.x;
        view.lastY = pos.y;
    });
    window.OnMouseButton([&view](gldx::win::Window& w, gldx::win::MouseButton button,
                                 gldx::win::KeyAction action, int) {
        // Left OR right button orbits. Left is the documented control; right is here
        // because a trackpad drag can be ambiguous about which button the OS reports,
        // and "nothing happens" is a much worse failure than "two buttons work".
        if (button != gldx::win::MouseButton::Left &&
            button != gldx::win::MouseButton::Right) return;
        if (std::getenv("GLDX_INPUT"))
            std::fprintf(stderr, "[input] button=%d action=%d\n", static_cast<int>(button),
                         static_cast<int>(action));
        view.dragging = action == gldx::win::KeyAction::Press;
        const gldx::win::Vec2d c = w.CursorPos();
        view.lastX = c.x;
        view.lastY = c.y;
    });
    window.OnScroll([&view](gldx::win::Window&, double, double dy) {
        // exp(-dy*0.12) and OrbitSettings::zoomFactor=0.9 give the same feel; the
        // clamp (0.8..30 m) lives in the settings so it cannot drift per call site.
        view.orbit.Scroll(static_cast<float>(dy) * 1.2f);
    });
    window.OnKey([&view, hudRaw](gldx::win::Window&, gldx::win::Key key,
                                 gldx::win::KeyAction action, int) {
        if (action == gldx::win::KeyAction::Release) return;
        switch (key) {
            // Keyboard orbit as a fallback, so the camera is never unreachable when
            // the pointer path misbehaves on some window manager.
            case gldx::win::Key::Left:  view.orbit.Drag(glm::vec2(-40.0f, 0.0f)); break;
            case gldx::win::Key::Right: view.orbit.Drag(glm::vec2(40.0f, 0.0f)); break;
            case gldx::win::Key::Up:    view.orbit.Drag(glm::vec2(0.0f, -30.0f)); break;
            case gldx::win::Key::Down:  view.orbit.Drag(glm::vec2(0.0f, 30.0f)); break;
            case gldx::win::Key::W: view.walk = !view.walk; break;
            case gldx::win::Key::G: view.ground = !view.ground; break;
            case gldx::win::Key::F: view.wireframe = !view.wireframe; break;
            // Action selection. Only records the request; the frame loop applies it
            // to the machine, because switching actions is a per-frame decision
            // (it needs the current phase) and must not happen inside a GLFW
            // callback that can fire between two of our own updates.
            // One helper for all of them: it records WHEN, so a one-shot action
            // (attack/jump) starts its clock on the key press rather than inheriting
            // "we are 3 s into the demo, which is past the end of the clip".
            // `App::Now()` is the demo's own clock (glfwGetTime is forbidden outside
            // the window library), and it is the same time base the frame loop uses.
            case gldx::win::Key::Num0: view.Request(Action::Idle, gldx::win::App::Get().Now()); break;
            case gldx::win::Key::Num1: view.Request(Action::Walk, gldx::win::App::Get().Now()); break;
            case gldx::win::Key::Num2: view.Request(Action::Run, gldx::win::App::Get().Now()); break;
            // `3` used to bind Action::Crouch. Removed on request: the standalone crouch
            // pose is gone from the keyboard, `4` (crouch-walk) is the one that is still
            // reachable. The enum and the pose source stay - the crouch tuning is what
            // crouch-walk is built from, so deleting it would break action 4 as well.
            case gldx::win::Key::Num4: view.Request(Action::CrouchWalk, gldx::win::App::Get().Now()); break;
            case gldx::win::Key::Num5: view.Request(Action::Attack, gldx::win::App::Get().Now()); break;
            case gldx::win::Key::Num6: view.Request(Action::Jump, gldx::win::App::Get().Now()); break;
            case gldx::win::Key::Num7: view.Request(Action::Sit, gldx::win::App::Get().Now()); break;
            case gldx::win::Key::Num8: view.Request(Action::Swim, gldx::win::App::Get().Now()); break;
            case gldx::win::Key::H:
                view.showHud = !view.showHud;
                hudRaw->hud.SetVisible(view.showHud);
                break;
            default: break;
        }
    });

    // Which action the `--on trace` table should walk. Resolved once, next to the
    // action parsing, so the table and `--action` cannot disagree.
    const std::string traceAction = view.trace
        ? flags.string("action", "walk") : std::string();

    // Naming channel: which family resolves this asset's bone names. `auto` (default)
    // lets the engine's general-purpose families compete; `mmd` picks the demo-side
    // MMD/PMX family. This is the switch that lets the SAME pose sources drive a
    // Mixamo-named rig and a Japanese-named one - the engine has no idea either exists.
    {
        // A .pmx file is MMD by construction, so auto-detect from the name rather than
        // forcing the user to remember a flag pair. `--naming auto|mmd` still wins.
        const bool looksMmd = modelPath.size() > 4 &&
                              modelPath.compare(modelPath.size() - 4, 4, ".pmx") == 0;
        const std::string namingOpt = flags.string("naming", looksMmd ? "mmd" : "auto");
        character.namingChannel = (namingOpt == "mmd") ? NamingChannel::Mmd : NamingChannel::Auto;
    }

    // Test hook: press a number key at a given wall-clock second, so the behaviour the
    // number keys produce can be reproduced from a script. Without it the only way to
    // exercise "press 5 at t = 5 s" was a human hand, which is how the bug below
    // survived: `--action attack` starts AT t = 0, where the old code was correct.
    //
    //   GLDX_PRESS_AT=5 GLDX_PRESS_KEY=5  -> treat as "the user pressed 5 at 5 s"
    const char* pressAtEnv = std::getenv("GLDX_PRESS_AT");
    const char* pressKeyEnv = std::getenv("GLDX_PRESS_KEY");
    const double pressAt = (pressAtEnv && *pressAtEnv) ? std::atof(pressAtEnv) : -1.0;
    const int pressKey = (pressKeyEnv && *pressKeyEnv) ? std::atoi(pressKeyEnv) : -1;
    const char* press2AtEnv = std::getenv("GLDX_PRESS_AT2");
    const char* press2KeyEnv = std::getenv("GLDX_PRESS_KEY2");
    const double press2At = (press2AtEnv && *press2AtEnv) ? std::atof(press2AtEnv) : -1.0;
    const int press2Key = (press2KeyEnv && *press2KeyEnv) ? std::atoi(press2KeyEnv) : -1;

    anim::FrameContext frameCtx;
    frameCtx.load        = &load;
    frameCtx.character   = &character;
    frameCtx.view        = &view;
    frameCtx.window      = &window;
    frameCtx.renderer    = &renderer;
    frameCtx.camera      = &camera;
    frameCtx.sprite      = &sprite;
    frameCtx.font        = &font;
    frameCtx.white       = &white;
    frameCtx.traceAction = &traceAction;
    frameCtx.pressAt     = pressAt;
    frameCtx.pressKey    = pressKey;
    frameCtx.press2At    = press2At;
    frameCtx.press2Key   = press2Key;

    // The loop itself lives in FrameLoop.cpp; see FrameLoop.h for why it is not a
    // lambda here any more.
    window.OnFrame([&frameCtx](const gldx::win::FrameInfo& info) {
        anim::RunFrame(frameCtx, info);
    });

    return gldx::win::App::Get().Run({flags.quitAfter()});
}
