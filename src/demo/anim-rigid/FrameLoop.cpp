// Implementation of the extracted per-frame loop. See FrameLoop.h for why it exists.
//
// Include order is the repo's module rule: every `#include` of a standard header comes
// first, then `import gldx;`, and only then the demo headers - they name gldx types, so
// they cannot be included before the module is imported.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

import gldx;
import gldxwin;

#include "FrameLoop.h"
#include "Probes.h"
#include "Setup.h"
#include "PaletteStage.h"
#include "ClothStage.h"
#include "ParticleCloth.h"

namespace anim {

void RunFrame(FrameContext& ctx, const gldx::win::FrameInfo& info) {
    // Re-bind the context to the names the body already uses. Keeping the body text
    // byte-identical is what makes this refactor reviewable: the moved code's diff is
    // "nothing".
    auto& load = *ctx.load;
    Character& character = *ctx.character;
    View& view = *ctx.view;
    gldx::win::Window& window = *ctx.window;
    gldx::Renderer& renderer = *ctx.renderer;
    gldx::Camera& camera = *ctx.camera;
    gldx::SpriteBatch& sprite = *ctx.sprite;
    gldx::Font& font = *ctx.font;
    gldx::Texture2D& white = *ctx.white;
    const std::string& traceAction = *ctx.traceAction;
    const double pressAt = ctx.pressAt;
    const int pressKey = ctx.pressKey;
    const double press2At = ctx.press2At;
    const int press2Key = ctx.press2Key;
    bool& pressDone = ctx.pressDone;
    bool& press2Done = ctx.press2Done;
    bool& firstFrame = ctx.firstFrame;

    // 分阶段计时（GLDX_PROFILE=1）。帧率问题只有拆开量才知道是谁：
    // `--off secondary` 这类开关改的是**行为**，用它来推断耗时会把
    // "这个阶段很快" 和 "这个开关没生效" 混在一起。
    const bool profile = std::getenv("GLDX_PROFILE") != nullptr;
    auto tick = [] { return std::chrono::steady_clock::now(); };
    auto msSince = [](auto a, auto b) {
        return std::chrono::duration<double, std::milli>(b - a).count();
    };
    const auto tp0 = profile ? tick() : decltype(tick()){};
    const auto tpA = profile ? tick() : decltype(tick()){};
    auto tpB = tpA, tpC = tpA, tpD = tpA, tpE = tpA, tpF = tpA;

    // Stage B: the worker finished, so build the GL objects on this thread.
    // The very first frame waits for it instead of drawing an empty stage:
    // the window is already up (that is what the worker is for), but a frame
    // that may or may not contain the character is not reproducible, and this
    // demo is verified by snapshotting a frozen clock. Blocking once here
    // costs the parse time and makes every later frame identical for
    // identical argv.
    if (firstFrame && load.valid()) {
        const auto t0 = std::chrono::steady_clock::now();
        load.wait();
        const auto t1 = std::chrono::steady_clock::now();
        std::fprintf(stderr, "[timing] parse (worker) = %.2f s\n",
                     std::chrono::duration<double>(t1 - t0).count());
        firstFrame = false;
    }
    if (load.valid() && load.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        auto result = load.get();
        if (result) {
            UploadCharacter(character, std::move(*result), view.report, traceAction.c_str());
        } else {
            character.error = result.error();
            std::fprintf(stderr, "[anim-rigid] load failed: %s\n", result.error().c_str());
        }
    }

    // The clock, frozen or not. Reading min(time, freezeAt) instead of
    // accumulating dt is what makes --freeze-at snapshots comparable: the
    // pose is a function of the clock, never of the frame rate.
    view.clock = (view.freezeAt > 0.0f) ? std::min(info.time, static_cast<double>(view.freezeAt))
                                        : info.time;
    const float animSeconds = static_cast<float>(view.clock);
    // The floor scrolls at the character's real speed, except while crouch-walking:
    // that gait lays down `strideScale()` of the standing stride per cycle (see the
    // crouchwalk branch below), so the ground must advance by the same factor or
    // the planted foot slides.
    const float scrollScale = (view.requestAction == Action::CrouchWalk
                               && character.crouchWalkSource)
                                  ? character.crouchWalkSource->strideScale() : 1.0f;
    view.scroll = view.speed * scrollScale * animSeconds;

    if (character.ready()) {
        const gldx::RiggedModel& model = character.model;

        // One-shot actions hand control back to idle when they end.
        //
        // Two rules here, and both were missing:
        //
        //  1. The timers must MEASURE from the moment the action was requested,
        //     not from the demo's own start. `oneShotFinished(t)` takes a clip
        //     time, and this used to pass the absolute clock - so by the time you
        //     had walked around for a second, `t >= Duration()` was already true
        //     and pressing 5 or 6 returned to idle on the very next frame. That
        //     read as "the number keys don't work for attack and jump".
        //  2. Auto-return is switched off under `--freeze-at`: a frozen frame is
        //     meant to sit exactly where the clock put it, and auto-returning
        //     would make attack/jump's final frame impossible to snapshot
        //     (`--action attack --freeze-at 2`).
        view.actionElapsed = animSeconds - view.actionStartedAt;
        if (view.freezeAt <= 0.0f
            && (view.requestAction == Action::Attack || view.requestAction == Action::Jump)
            && character.oneShotFinished(view.requestAction, view.actionElapsed)) {
            view.Request(Action::Idle, animSeconds);
        }

    // Simulated key press (see GLDX_PRESS_AT above). It goes through the same
    // View::Request the OnKey handler uses, so this exercises the real path.
    if (!press2Done && press2At >= 0.0 && animSeconds >= press2At && press2Key >= 0) {
        press2Done = true;
        static const Action kByKey2[9] = {Action::Idle, Action::Walk, Action::Run,
                                         Action::Crouch, Action::CrouchWalk,
                                         Action::Attack, Action::Jump, Action::Sit,
                                         Action::Swim};
        if (press2Key < 9) view.Request(kByKey2[press2Key], animSeconds);
    }
    if (!pressDone && pressAt >= 0.0 && animSeconds >= pressAt && pressKey >= 0) {
        pressDone = true;
        static const Action kByKey[9] = {Action::Idle, Action::Walk, Action::Run,
                                         Action::Crouch, Action::CrouchWalk,
                                         Action::Attack, Action::Jump, Action::Sit,
                                         Action::Swim};
        if (pressKey < 9) view.Request(kByKey[pressKey], animSeconds);
    }
    // The clock every TIME-DRIVEN action is sampled at.
    //
    // It is the clip's own time - `now - when the action was requested` - not the
    // demo's absolute clock. Sampling at the absolute clock was the reason the
    // number keys looked dead for attack and jump: `--action attack` starts at
    // t = 0, where the two clocks coincide, so it always looked right; but press 5
    // five seconds into a session and the clip was sampled at t = 5.0 s, which is
    // past its end, i.e. it clamped to the last frame - the recovery stance. The
    // auto-return timer was measured the same wrong way, so it handed control back
    // to idle on the very next frame. Both are fixed by using one clock.
    const float clipSeconds = view.actionElapsed;

    const float phase = character.phaseFor(view.speed, animSeconds);

    // ---- every action goes through the state machine, so switching is a
    // ---- CROSS-FADE instead of a cut ----
    //
    // The demo used to pick a source and call Sample() on it directly. That is right
    // for a reference still (`--freeze-at` frames must be exactly the source's own
    // pose) but wrong for the interactive path: pressing a number key snapped the
    // character from one pose to a completely different one in a single frame.
    //
    // Now both paths go through `machine`: the same source, the same clock, but the
    // request is a *transition*. Two consequences worth naming:
    //
    //   * The clip clock the machine keeps is what gets sampled, so `clipSeconds` is
    //     no longer the sampling argument - it is what the auto-return rule reads,
    //     and what the machine is fed (one dt per frame).
    //   * The two phase-driven gaits (walk / crouchwalk) are NOT sampled at machine
    //     time: the demo owns the treadmill, so their phase comes from `phase`
    //     above. Both are fed through the machine anyway so that walk -> crouchwalk
    //     and walk -> run blend like everything else.
    // A frame's dt, CLAMPED. The first frame blocks on the model load (seconds), and
    // a machine fed that dt finishes any 0.18 s transition inside a single frame -
    // which is exactly how "the cross-fade does not happen for some switches"
    // appeared: the switch worked, the transition was over before the first frame
    // the new pose could be seen on. 50 ms cap = never let one stalled frame skip a
    // visible transition, still long enough for real frame times.
    const float rawDt = animSeconds - view.lastAnimSeconds;
    const float dt = std::clamp(rawDt, 0.0f, 0.05f);
    view.lastAnimSeconds = animSeconds;

    if (!view.machineInitialised) {
        character.machine.Set(character.sourceFor(view.requestAction));
        view.machineInitialised = true;
    } else if (view.freezeAt > 0.0f) {
        // ---- a frozen frame is the ACTION, not a cross-fade in progress ----
        //
        // `dt` is derived from `animSeconds`, which `--freeze-at` clamps. So dt = 0
        // and the machine's blend weight can never advance: the pose stays frozen
        // at the FIRST blend sample, which is the previous action. Pressing sit (or
        // passing `--action sit`) therefore showed the character still standing -
        // measured: `current == sit`, `Sample` reporting thigh = -76.8 deg, and a
        // picture of a standing character, because the drawn pose was 100 % walk.
        //
        // Hard-cutting here is also the correct semantics: the caller asked for a
        // specific action's pose at a specific time, not for the transition into it.
        //
        // Only when it CHANGED: `Set` resets `currentTime_`, so calling it every
        // frame pins the source's clock at 0 and the drawn pose is always t=0 of the
        // action rather than the frozen time the caller asked for.
        if (character.machine.Current() != character.sourceFor(view.requestAction)) {
            character.machine.Set(character.sourceFor(view.requestAction));
        }
        character.machine.SetCurrentTime(animSeconds);
    } else {
        gldx::AnimTransition transition;
        transition.seconds = 0.18f;
        transition.atContact = false;

        // Forward the request ONLY when it is new (see View::Request).
        //
        // This is the bug that made the jump "glued to the floor": the request state
        // persists for the whole action, so this used to re-request on EVERY frame.
        // `AnimStateMachine::Request` treats "same source as current" as a no-op -
        // but for a ONE-SHOT action the right reading of a repeat is "start over",
        // and the machine cannot know that. The result was a jump that restarted at
        // t = 0 every frame, i.e. forever frozen in the crouch phase: `--on trace`
        // showed sole rising to 1.13 m (it starts once there) while pressing 6
        // showed no lift at all.
        if (view.requestSerial != view.lastSentSerial) {
            view.lastSentSerial = view.requestSerial;
            const gldx::AnimPoseSource* want = character.sourceFor(view.requestAction);
            // One-shot actions RESTART; looping ones just request.
            //
            // `Request` is a no-op when the source is already current, which is right
            // for a gait (the caller re-requests every frame and must not reset the
            // phase) but wrong for jump/attack: tapping 6 while a jump is mid-air has
            // to play the jump again from its first frame. Without this the second
            // press was swallowed and the character froze part-way through the
            // previous jump.
            const bool oneShot = (view.requestAction == Action::Jump
                                  || view.requestAction == Action::Attack);
            if (oneShot) {
                character.machine.Restart(want, transition);
            } else {
                character.machine.Request(want, transition);
            }
        }
        character.machine.Update(dt);
    }




    // Lightweight guard: a null source (rig not uploaded yet) leaves the pose alone.
    if (character.machine.Current() != nullptr) {
        const gldx::AnimPoseSource* cur = character.machine.Current();
        const gldx::AnimPoseSource* nxt = character.machine.Pending();

        // For the phase-driven gaits, drive the machine's own clock from the
        // treadmill phase so the feet stay in step with the floor. This is legal
        // because the machine's time for a looping source IS its phase.
        if (cur == character.walkSource.get() || cur == character.crouchWalkSource.get()) {
            const float stride = (cur == character.crouchWalkSource.get())
                                     ? character.crouchWalkSource->strideScale() : 1.0f;
            character.machine.SetCurrentTime(character.walkTimeFor(phase * stride));
        }

        if (nxt == nullptr) {
            character.machine.Evaluate(character.pose);
        } else {
            // Mid-transition. The machine blends the two sources it was given, and
            // for the gaits that means both at the same phase (a walk-to-run blend
            // that ran at two different phases would scrub). Sample them here
            // instead: drive the machine's two times, then let it blend.
            if (nxt == character.walkSource.get() || nxt == character.crouchWalkSource.get()) {
                character.machine.SetPendingTime(character.walkTimeFor(phase));
            }
            character.machine.Evaluate(character.pose);
        }

        // ---- 手指：所有动作共用一处，按动作给不同握持度 ----
        //
        // 手指不属于任何动作源的调参范围（它们没有摇晃物理，也没有碰撞），但少了
        // 这一段整条手臂就以"张开的巴掌"收尾——实测渲染里两只手是向外张开的扇子，
        // 走、跑、蹲走都一样。放在这里而不是各动作源里，是因为"手多松"是动作的
        // 属性，而"怎么弯"是骨架的属性，两者分开就不会出现某个动作忘了弯。
        {
            // 跑的时候是握拳，走路是放松的半握，游泳要张掌。
            float curl = 0.55f;
            float thumb = 0.30f;
            switch (view.requestAction) {
                case Action::Idle:   curl = 0.45f; thumb = 0.24f; break;
                case Action::Walk:   curl = 0.55f; thumb = 0.30f; break;
                case Action::Run:    curl = 0.95f; thumb = 0.50f; break;
                // Crouch and crouch-walk share one hand: they are the same action held
                // at a phase, so the fingers must not change when the phase starts
                // moving. Leaving `CrouchWalk` out of this switch was also the demo's
                // only -Wswitch warning - it silently fell through to the walk value.
                case Action::Crouch:
                case Action::CrouchWalk: curl = 0.62f; thumb = 0.34f; break;
                case Action::Sit:    curl = 0.45f; thumb = 0.24f; break;
                case Action::Swim:   curl = 0.12f; thumb = 0.06f; break;
                case Action::Attack: curl = 0.90f; thumb = 0.48f; break;
                case Action::Jump:   curl = 0.70f; thumb = 0.38f; break;
            }
            if (const char* ov = std::getenv("GLDX_CURL"))
                curl = static_cast<float>(std::atof(ov));
            if (const char* ov = std::getenv("GLDX_TCURL"))
                thumb = static_cast<float>(std::atof(ov));
            // 弯曲轴是 side，不是 forward：绕 forward 转等于让手指沿自身长轴
            // 自转（画面完全不变，实测 curl 0 -> 2.5 只有 0 像素差异）。
            glm::vec3 curlAxis = character.rig.side;
            if (const char* ax = std::getenv("GLDX_CURLAXIS")) {
                const char c = ax[0];
                curlAxis = (c == 's') ? character.rig.side
                         : (c == 'u') ? character.rig.up
                                      : character.rig.forward;
            }
            gldx::CurlFingers(character.pose, character.model.restWorld(), character.rig,
                              curlAxis, curl, thumb);
        }

        // ---- 把肘部旋转与位置都带给挂在上臂下的 `捩` 骨 ----
        //
        // MMD 手臂有两套 twist 骨，位置不同：
        //   左腕捩  -> 挂在 `左腕`(上臂) 下，是 `左ひじ` 的父级
        //   左手捩  -> 挂在 `左ひじ` 下（自动继承肘部，无需处理）
        //   右腕捩1 -> **直接挂 `右腕` 下**，是 `右腕捩` 的兄弟
        //
        // 手套/袖套网格的主导骨骼是 `左手捩` 与 `右腕捩1`（GLDX_MESHDOM 量得）。
        // pose 代码只转 `armUp`/`armLow`，所以挂在上臂下的 twist 骨跟着上臂走、却
        // 不跟着肘弯曲；而且它们的**原点在肩部**，旋转不会把它沿手臂移动。
        // 两件事叠加就是"袖套横在腰前、小臂从它中间穿过"。
        //
        // 先做一次世界快照，算完所有目标再统一应用：边算边改会让后一根骨的
        // `want` 被前一根的改动污染（实测同帧内前臂世界 y 从 1.283 漂到 1.181）。
        {
            std::vector<glm::mat4> wsnap;
            character.model.skeleton().ComputeWorld(character.pose, character.model.Mat4(),
                                                    wsnap);
            struct Move { int bone; glm::mat4 target; glm::mat4 invParent; };
            std::vector<Move> moves;
            for (int tb : character.twistBones) {
                int sd = 0;
                for (; sd < gldx::kRigSides; ++sd)
                    if (character.rig.armUp[sd] >= 0 &&
                        character.model.skeleton().bones()[(std::size_t)tb].parent ==
                            character.rig.armUp[sd])
                        break;
                if (sd >= gldx::kRigSides) continue;
                const int low = character.rig.armLow[sd];
                if (low < 0) continue;

                // 朝向：**直接取前臂的世界旋转**，不是复制局部增量。
                //
                // 复制增量只在这根骨的 rest 朝向与前臂一致时才对；这具资产里它们
                // 不一致，于是袖套的开口朝上、没有包住小臂（位置对、朝向错）。
                // 袖套是套在腕上的筒，它的轴向必须与前臂轴向一致，所以直接对齐。
                const glm::mat4& foreRest =
                    character.model.skeleton().bones()[(std::size_t)low].restLocal;
                (void)foreRest;

                // 位置：把它挪到前臂关节处。`armLow` 是它的**兄弟**，旋转不改变
                // 原点位置，所以必须显式平移过来（实测差 37 cm）。
                const int par = character.model.skeleton().bones()[(std::size_t)tb].parent;
                if (par < 0 || static_cast<std::size_t>(par) >= wsnap.size()) continue;
                // Where it belongs: the posed forearm transformed by the bind-pose
                // offset between them. Putting it at the elbow (the first attempt)
                // left it 17 cm high, because the cuff's geometry sits part-way down
                // the forearm - `左手捩` proves it by already hanging there.
                const std::size_t idx =
                    static_cast<std::size_t>(&tb - character.twistBones.data());
                const glm::vec3 bindOff =
                    (idx < character.twistForearmOffset.size())
                        ? character.twistForearmOffset[idx] : glm::vec3(0.0f);
                const glm::mat4 foreWorld = wsnap[(std::size_t)low];
                const glm::vec3 want =
                    glm::vec3(foreWorld * glm::vec4(bindOff, 1.0f));
                // Build the world transform the cuff's bone SHOULD have: the forearm's
                // rotation (so the cylinder's axis matches the arm) at the target
                // position. Then convert to local via the parent's inverse.
                glm::mat4 targetWorld = foreWorld;
                targetWorld[3] = glm::vec4(want, 1.0f);
                const glm::mat4 invParent = glm::inverse(wsnap[(std::size_t)par]);
                moves.push_back({tb, targetWorld, invParent});
            }
            for (const Move& mv : moves)
                character.pose[(std::size_t)mv.bone] = mv.invParent * mv.target;

        }

        // Swim is the one action that needs a ROOT rotation, and it cannot live in
        // the pose sources (they write LOCAL matrices; this is a WORLD-axis rotate).
        // It is applied AFTER the blend so a walk -> swim transition tilts the body
        // in gradually - the machine's weight is what makes that smooth, and
        // rotating before the blend would blend a lying body with a standing one.
        // The prone rotation is NOT applied here any more: the swim source owns it
        // (ProceduralSwim::SetProneAngle) because it must be in the same coordinate
        // frame as the arm target directions computed inside Sample. Rotating
        // afterwards left the arms almost motionless - the target direction and the
        // rest direction were nearly parallel, so acos() gave a tiny angle. Only
        // the blend weight scaling still belongs here, and that is now expressed by
        // temporarily overriding the source's prone angle during the transition.
        (void)cur;
        (void)nxt;

        // ---- carry the elbow rotation onto twist bones hung under the upper arm ----
        //
        // `捩` bones that are children of `armUp` do not inherit the elbow: the pose
        // sources rotate `armLow`, and those bones are its siblings, not its
        // children. Gloves and cuffs are weighted to them, so without this the cuff
        // stays on the upper arm's line while the forearm swings away - measured as
        // "the cuff hangs beside the waist and the arm passes through it".
        //
        // Copying `armLow`'s local rotation is the correct amount: a twist bone is
        // the same segment of the arm, so it must bend with the same joint.
        for (int tb : character.twistBones) {
            int sd = 0;
            for (; sd < gldx::kRigSides; ++sd)
                if (character.rig.armUp[sd] >= 0 &&
                    model.skeleton().bones()[(std::size_t)tb].parent == character.rig.armUp[sd])
                    break;
            if (sd >= gldx::kRigSides) continue;
            const int low = character.rig.armLow[sd];
            if (low < 0) continue;
            // Relative rotation of the elbow w.r.t. its parent, in the upper arm's
            // frame; applying it to the twist bone makes both bend together.
            const glm::mat4 rel = character.pose[(std::size_t)low];
            const glm::mat4 restLow = model.skeleton().bones()[(std::size_t)low].restLocal;
            const glm::mat4 delta = rel * glm::inverse(restLow);
            character.pose[(std::size_t)tb] =
                model.skeleton().bones()[(std::size_t)tb].restLocal * delta;
            {
                std::vector<glm::mat4> wcheck;
                model.skeleton().ComputeWorld(character.pose, model.Mat4(), wcheck);
                const glm::vec3 want = glm::vec3(wcheck[(std::size_t)low][3]);
                const glm::vec3 have = glm::vec3(wcheck[(std::size_t)tb][3]);
                // `TranslateBone` folds a WORLD offset into the bone's rest frame, but
                // `have`/`want` are world positions AFTER the parent chain has moved.
                // The parent of this twist bone is the upper arm, which is posed, so
                // the offset has to be expressed in the bone's CURRENT frame - the
                // rest frame is the wrong basis and the move lands somewhere else.
                //
                // Convert through the bone's current world rotation instead.
                // The world matrices here are NOT pure rotations: they carry the
                // rig's unit scale, so `transpose(mat3(world))` is not an inverse and
                // shrinks a 0.1 m correction to 0.004. Convert through the parent's
                // LOCAL-to-world instead: the offset the child needs in its own local
                // space is the world delta expressed in the parent's frame, divided by
                // the parent's scale.
                const int par = model.skeleton().bones()[(std::size_t)tb].parent;
                if (par < 0 || static_cast<std::size_t>(par) >= wcheck.size()) continue;
                const glm::mat4 parentWorld =
                    model.Mat4() * wcheck[(std::size_t)par];
                (void)parentWorld;
                const glm::mat3 parBasis = glm::mat3(wcheck[(std::size_t)par]);
                const float scale = glm::length(parBasis[0]);
                if (!(scale > 1e-6f)) continue;
                // World delta -> parent-local delta (rotation only, then unscale).
                const glm::mat3 rot = parBasis / scale;
                const glm::vec3 localOffset =
                    glm::transpose(rot) * (want - have) / scale;
                character.pose[(std::size_t)tb][3] += glm::vec4(localOffset, 0.0f);
            }
        }
        ProbeTwistCheck(character);
    }

        // The chains are the only stage that carries state across frames, and the only
        // place --freeze-at can break A/A equality; see ClothStage.h for the two paths.
        tpB = profile ? tick() : tpB;
        RunSecondaryMotion(character, view, model, static_cast<float>(info.dt), info.time);
        tpC = profile ? tick() : tpC;

        // Skinning + ground contact + "sit the character on the floor" is one stage:
        // it must run in that order and all three steps operate on character.palette.
        BuildGroundPalette(character, view, model, clipSeconds);
        RunParticleCloth(character, view, model, static_cast<float>(info.dt));
        tpD = profile ? tick() : tpD;
        // Diagnostics (all env-gated, all pure readers of the finished pose) live in
        // Probes.cpp so the functional code around them - finger curl, twist bones,
        // seated lift, ground solve - is not interleaved with measurement.
        ProbePenetration(character, view);
        ProbeSkirtTrace(character, view);
        ProbeSkirtSymmetry(character);
        ProbeHairTip(character);
        ProbeLimbsAndHands(character, view);
    }

    const float aspect = info.fbHeight > 0
                             ? static_cast<float>(info.fbWidth) / static_cast<float>(info.fbHeight)
                             : 1.0f;
    // 拖拽的兜底：直接查按键状态，不信按下事件。
    //
    // 按下事件只有一条路径能到达（OnMouseButton）。若它因为窗口焦点、触控板
    // 手势归属等原因没送到，`view.dragging` 永远是 false，光标回调里第一句就
    // return——表现正是"按住拖，视角不动"。这里每帧查一次物理按键状态，按下
    // 事件丢了也照样能转。
    if (!view.dragging &&
        (window.MouseIsDown(gldx::win::MouseButton::Left) ||
         window.MouseIsDown(gldx::win::MouseButton::Right))) {
        view.dragging = true;
        const gldx::win::Vec2d c = window.CursorPos();
        view.lastX = c.x;
        view.lastY = c.y;
    } else if (view.dragging &&
               !window.MouseIsDown(gldx::win::MouseButton::Left) &&
               !window.MouseIsDown(gldx::win::MouseButton::Right)) {
        // 松开事件丢了也要能停下来，否则光标一动就转。
        view.dragging = false;
    }
    // `GLDX_SIM_DRAG=1`: synthesise the exact call the mouse callback would make,
    // bypassing event delivery. If the picture does NOT change with this on, the
    // fault is in the render path (Apply/settings); if it DOES change, the fault is
    // that the cursor/button events never arrive. Reading the code cannot tell those
    // two apart, and they need completely different fixes.
    if (std::getenv("GLDX_SIM_DRAG")) {
        static int simFrames = 0;
        if (++simFrames == 20) {
            view.orbit.Drag(glm::vec2(120.0f, 0.0f));
            std::fprintf(stderr, "[simdrag] yaw now %.4f\n",
                         (double)view.orbit.settings().yaw);
        }
    }
    // `GLDX_INPUT=1` prints every event the window library actually delivers, so
    // "the drag does nothing" can be split into "no events" vs "events ignored".
    if (std::getenv("GLDX_INPUT")) {
        std::fprintf(stderr, "[input] frame=%d dragging=%d yaw=%.4f\n", view.drawCalls,
                     view.dragging ? 1 : 0, (double)view.orbit.settings().yaw);
    }
    view.orbit.Apply(view.fov, aspect, 0.05f, 200.0f);
    camera = view.orbit.camera();

    gldx::RenderFrame frame;
    frame.fbWidth     = info.fbWidth;
    frame.fbHeight    = info.fbHeight;
    frame.smoothedFps = info.smoothedFps;
    frame.camera      = &camera;
    frame.viewProj    = camera.ViewProjection();
    frame.overlay.sprite = &sprite;
    frame.overlay.font   = &font;
    frame.overlay.white  = &white;

    tpE = profile ? tick() : tpE;
    renderer.Render(frame);
    tpF = profile ? tick() : tpF;
    if (profile) {
        static int pn = 0;
        if (pn++ % 30 == 0)
            std::fprintf(stderr,
                         "[prof] pose=%.2f cloth=%.2f palette=%.2f "
                         "camera=%.2f render=%.2f total=%.2f ms\n",
                         msSince(tpA, tpB), msSince(tpB, tpC), msSince(tpC, tpD),
                         msSince(tpD, tpE), msSince(tpE, tpF), msSince(tp0, tpF));
    }
}

}  // namespace anim
