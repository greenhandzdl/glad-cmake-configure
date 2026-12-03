// Implementation of the secondary-motion stage. See ClothStage.h.
//
// Include order is the repo's module rule: standard headers, then `import`, then the
// demo headers that name gldx types.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

import gldx;

#include "ClothStage.h"
#include "ParticleCloth.h"

namespace anim {

void RunSecondaryMotion(Character& character, View& view, const gldx::RiggedModel& model,
                        float frameDt, double now) {
    (void)now;
    // ---- secondary motion: stepped by the CLOCK, not by the wall clock ----
    //
    // The chains are the only stage that carries state across frames (the solver
    // integrates a spring from the previous frame's angular velocity), which
    // makes them the only place `--freeze-at` can break A/A byte equality: with
    // `frameDt` the frozen frame still depends on how many frames happened to
    // run before the freeze.
    //
    // The first fix was `dt = 0` when frozen. That did make A/A exact, and it
    // also froze the cloth, hair and tail SOLID - a regression test that passes
    // by disabling the feature is not a pass. The honest fix is a FIXED step
    // tied to the same clock the pose uses: the chains advance by
    // `kSecondaryStep` per frame while the clock runs, so their state is a
    // function of elapsed time rather than of frame count.
    constexpr float kSecondaryStep = 1.0f / 60.0f;
    // ---- frozen means: settle the chains ONCE, then stop ----
    //
    // "Keep advancing with a fixed step" trades one bug for another: the step
    // count is frames, the frame count is wall-clock, and three runs produced
    // three different md5s. The chain state has to become a function of the
    // frozen INSTANT, not of how long the process kept drawing.
    //
    // So the settle happens exactly once, the first frame after the clock stops:
    // run the solver for a fixed `kSettleSteps` at the fixed step, which is
    // enough for these spring constants to reach steady state. Every later frame
    // passes dt = 0, which skips the integration but keeps the write-back (the
    // pose is rebuilt from the source every frame, so the angles must be
    // re-applied or the chains snap back to rest).
    constexpr int kSettleSteps = 600;
    // ---- 结算是"冻结姿态"的纯函数，所以必须等时钟**真的**停住 ----
    //
    // 判据不能是 `view.freezeAt > 0.0f`（"命令行要求冻结"，第一帧就满足）：那时
    // `now` 是每次运行都不同的墙钟，结算被喂进 t≈0.2 s 的姿态而快照画在 t=1.0 s
    // 的姿态上——这正是"同一个二进制、同样 argv、逐字节不同"的来源。`view.clock`
    // 是 `min(now, freezeAt)`，只有 now 越过 freezeAt 之后它才恒等于 freezeAt。
    const bool clockFrozen =
        view.freezeAt > 0.0f && view.clock >= static_cast<double>(view.freezeAt);
    if (clockFrozen) {
        if (!character.secondarySettled) {
            character.secondarySettled = true;
            character.secondarySettleSteps = kSettleSteps;
        }
        // Spend the WHOLE budget in this one frame. Advancing one step per
        // frame made "has the cloth settled yet" a function of the frame rate
        // (measured: three runs, three different md5s), because the snapshot
        // arrives after a variable number of frames.
        if (character.secondarySettleSteps > 0) {
            // 结算前把弹簧状态复位到静止。
            //
            // 不复位时，结算的**起点**是"冻结前跑了多少帧"的残留：那个帧数
            // 由墙上时钟决定，每次运行都不同。600 步只能压到 1e-3 量级，
            // 而 2.2 m 视距下 1 mm 正好是一像素——于是同一个 --freeze-at
            // 快照两次跑出上万像素差异（实测 1697~14803）。复位之后结算
            // 成为"冻结姿态"的纯函数，与跑了几帧无关。
            if (!std::getenv("GLDX_NO_RESET_SETTLE")) {
                for (int ci = 0; ci < gldx::RigChainKindCount; ++ci) {
                    if (!character.rig.hasChain(static_cast<gldx::RigChainKind>(ci))) continue;
                    character.chainSolvers[ci].Reset(character.rig.chains[ci]);
                }
            }
            // 每一步都从**冻结姿态**重新施加角度，而不是在上一步的结果上继续
            // 右乘。`Solve` 的写回是 `local[bone] *= rot`，600 步连着叠的话
            // 世界矩阵已经被转过 600 次，而结算循环里 `tuck` 的侧向符号在读
            // 那个世界——量出来的目标不是冻结姿态的。
            const std::vector<glm::mat4> settleBase = character.pose;
            for (int si = 0; si < character.secondarySettleSteps; ++si) {
                character.pose = settleBase;
                std::vector<glm::mat4> smWorldSettle;
                model.skeleton().ComputeWorld(character.pose, model.Mat4(), smWorldSettle);
                for (int ci = 0; ci < gldx::RigChainKindCount; ++ci) {
                    const auto kind = static_cast<gldx::RigChainKind>(ci);
                    if (!character.rig.hasChain(kind)) continue;
                    // 裙摆由粒子布接管时，角度链不再解算它。
                    if (character.particleCloth && ParticleClothActive(view) &&
                        kind == gldx::RigChainKind::Skirt) {
                        continue;
                    }
                    if (std::getenv("GLDX_NO_SECONDARY")) continue;   // A/B switch
                    character.chainSolvers[ci].SetClock(static_cast<float>(view.clock));
                    character.chainSolvers[ci].Solve(
                        character.rig.chains[ci], character.pose, smWorldSettle,
                        model.restWorld(), character.chainTune[ci], kSecondaryStep);
                }
            }
            // 结算结束时 pose 里是"冻结姿态 + 最后一次角度"；下面那段常规
            // 二次运动还会再施加一次同样的角度（dt=0 只跳过积分、不跳过写回）。
            // 不还原就等于把同一份旋转乘两遍，链比结算出来的更外翻。
            character.pose = settleBase;
            character.secondarySettleSteps = 0;
            if (std::getenv("GLDX_SETTLEHASH")) {
                // 结算结果的指纹：哪条链的哪个数字在两次运行之间不同，
                // 就指向那一层，不必再猜。
                double acc = 0.0;
                for (int ci = 0; ci < gldx::RigChainKindCount; ++ci) {
                    if (!character.rig.hasChain(static_cast<gldx::RigChainKind>(ci)))
                        continue;
                    acc += character.chainSolvers[ci].StateFingerprint();
                }
                std::fprintf(stderr, "[settlehash] %.9f\n", acc);
            }
        }
        character.secondaryDt = 0.0f;
    } else {
        character.secondarySettled = false;
        character.secondarySettleSteps = 0;
        character.secondaryDt =
            std::min(std::clamp(static_cast<float>(frameDt), 0.0f, 0.05f), kSecondaryStep);
    }

    // ---- secondary motion: tail / skirt / hair / ears ----
    //
    // Runs BETWEEN the pose evaluation and skinning, and it is the only stage
    // that carries state across frames. Ordering is forced: the solver reads
    // each chain's ROOT world transform, so world matrices must exist first,
    // and it writes LOCAL matrices, so skinning must come after.
    //
    // Assets without these bones leave every chain empty and this loop body
    // never runs - that is what "optional" means here.
    {
        std::vector<glm::mat4> smWorld;
        model.skeleton().ComputeWorld(character.pose, model.Mat4(), smWorld);
        for (int ci = 0; ci < gldx::RigChainKindCount; ++ci) {
            const auto kind = static_cast<gldx::RigChainKind>(ci);
            if (!character.rig.hasChain(kind)) continue;
            if (character.particleCloth && ParticleClothActive(view) &&
                        kind == gldx::RigChainKind::Skirt) {
                        continue;
                    }
            if (std::getenv("GLDX_NO_SECONDARY")) continue;   // A/B switch
            // 呼吸相位跟着动画时钟走，不跟帧数走（见 ChainSolver::SetClock）。
            character.chainSolvers[ci].SetClock(static_cast<float>(view.clock));
            const gldx::ChainTuning& tk = character.chainTune[ci];
            character.chainSolvers[ci].Solve(character.rig.chains[ci], character.pose,
                                             smWorld, model.restWorld(), tk,
                                             character.secondaryDt);
        }
    }
}

}  // namespace anim
