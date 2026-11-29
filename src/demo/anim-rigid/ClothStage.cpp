// Implementation of the secondary-motion stage. See ClothStage.h.
//
// Include order is the repo's module rule: standard headers, then `import`, then the
// demo headers that name gldx types.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <vector>

import gldx;

#include "ClothStage.h"
#include "ClothProbes.h"

namespace anim {

void RunSecondaryMotion(Character& character, View& view, const gldx::RiggedModel& model,
                        float frameDt, double now) {
    // Real seconds since the previous frame, clamped: the first frame after the
    // model loads blocks for seconds, and integrating a spring over that whole
    // interval would fling every chain.
    // ---- secondary motion: stepped by the CLOCK, not by the wall clock ----
    //
    // The chains are the only stage that carries state across frames (the solver
    // integrates a spring from the previous frame's angular velocity), which
    // makes them the only place `--freeze-at` can break A/A byte equality: with
    // `frameDt` the frozen frame still depends on how many frames happened to
    // run before the freeze.
    //
    // The first fix was `dt = 0` when frozen. That did make A/A exact, and it
    // also froze the cloth, hair and tail SOLID - measured against
    // `GLDX_NO_SECONDARY`: 0 differing pixels at t=0.5 and t=0.8, i.e. the
    // exact "clothes do not move" failure this whole layer exists to avoid. A
    // regression test that passes by disabling the feature is not a pass.
    //
    // The honest fix is a FIXED step tied to the same clock the pose uses: the
    // chains advance by `kSecondaryStep` per frame while the clock runs, so
    // their state is a function of elapsed time rather than of frame count.
    // Freezing then means "stop advancing", and the accumulated state at the
    // frozen instant is the same on every run.
    constexpr float kSecondaryStep = 1.0f / 60.0f;
    // While the clock runs: advance by the real frame time, capped so a stall
    // cannot fling the springs. While frozen: keep advancing at the FIXED step,
    // because "frozen" means the POSE stopped, not that the cloth stopped.
    //
    // A frozen pose is a steady state, and the chains must be given time to
    // settle INTO it - a skirt that was mid-swing when the clock stopped would
    // otherwise be photographed mid-flight and every frozen frame would show a
    // different amount of fabric lag. Settling at a fixed step makes the frozen
    // picture a property of "how long has it been frozen", and the snapshot is
    // taken at a fixed GLDX_SNAPSHOT_AT, so the answer is the same every run.
    // ---- frozen means: settle the cloth ONCE, then stop ----
    //
    // Writing the obvious "keep advancing with a fixed step" trades one bug for
    // another: the step count is frames, the frame count is wall-clock, and
    // three runs produced three different md5s. The chain state has to become a
    // function of the frozen INSTANT, not of how long the process kept drawing.
    //
    // So the settle happens exactly once, the first frame after the clock stops:
    // run the solver for a fixed `kSettleSteps` at the fixed step, which is
    // enough for these spring constants to reach steady state (stiffness 0.22-0.30
    // per step ⇒ under 1 % of the initial offset remains after ~1 s of steps).
    // Every later frame passes dt = 0, which is a no-op for the solver.
    constexpr int kSettleSteps = 600;
    // ---- 结算是"冻结姿态"的纯函数，所以必须等时钟**真的**停住 ----
    //
    // 这里原来判的是 `view.freezeAt > 0.0f`，那是"命令行要求冻结"，不是
    // "时钟已经停住"——第一帧就满足它。而第一帧的 `now` 是从 Run() 开始
    // 到这一帧帧首的墙钟，每次运行都不同（窗口/GL 上下文/字体初始化的耗时，
    // 实测 0.19~0.26 s，加载模型那次阻塞不在里面，因为 now 在 onFrame
    // 之前就采好了）。于是：
    //
    //   · 结算被喂进 t≈0.2 s 的姿态，
    //   · 快照却在 t=1.0 s 的姿态上画出来，
    //
    // 既不是同一个姿态，两次运行也不一样——这正是"同一个二进制、同样 argv、
    // 逐字节不同"的来源（实测 46 万字节差异、settlehash 5.108/4.884/4.913）。
    // 复位弹簧、改呼吸时钟都治不了它，因为结算的**输入**每次就差一点。
    //
    // 判据只能是"时钟被钳住了"：`view.clock` 是 `min(now, freezeAt)`，
    // 只有 now 越过 freezeAt 之后它才恒等于 freezeAt。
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
            // 右乘。`Solve` 的写回是 `local[bone] *= rot`，600 步连着叠的
            // 话世界矩阵已经被转过 600 次，而结算循环里的探针、摆腿信号、
            // `tuck` 的侧向符号全都在读那个世界——量出来的目标不是冻结姿态的。
            const std::vector<glm::mat4> settleBase = character.pose;
            // 输入指纹（与 [settlehash] 的输出指纹并排）：三次运行若输入一致
            // 而输出不同，则非确定性在解算器内部；若输入也不一致，则上游的
            // 姿态/探针路径才是源头。见 HANDOFF §1 的"不要继续猜"。
            if (std::getenv("GLDX_SETTLEINPUT")) {
                auto hashMats = [](const std::vector<glm::mat4>& v) {
                    double h = 0.0;
                    for (std::size_t b = 0; b < v.size(); ++b)
                        for (int r = 0; r < 4; ++r)
                            for (int c = 0; c < 4; ++c)
                                h += static_cast<double>(v[b][r][c]) *
                                     static_cast<double>(b * 16 + r * 4 + c) + 1.0;
                    return h;
                };
                std::vector<glm::mat4> inWorld;
                model.skeleton().ComputeWorld(settleBase, model.Mat4(), inWorld);
                const ClothProbes ip = BuildClothProbes(character, inWorld);
                double probeHash = 0.0;
                auto accVec = [&probeHash](const std::vector<glm::vec3>& vs) {
                    for (std::size_t i = 0; i < vs.size(); ++i)
                        for (int c = 0; c < 3; ++c)
                            probeHash += static_cast<double>(vs[i][c]) *
                                         static_cast<double>(i * 3 + c) + 1.0;
                };
                accVec(ip.legs); accVec(ip.hands); accVec(ip.armMids);
                const GaitSwing ig = ComputeGaitSwing(character, inWorld);
                int chainCount = 0;
                for (int ci = 0; ci < gldx::RigChainKindCount; ++ci)
                    if (character.rig.hasChain(static_cast<gldx::RigChainKind>(ci))) ++chainCount;
                std::fprintf(stderr,
                    "[settleinput] clock=%.9f pose=%.9f world=%.9f probes=%.9f "
                    "gaitL=%.9f gaitR=%.9f nLegs=%zu nHands=%zu nMids=%zu chains=%d\n",
                    view.clock, hashMats(settleBase), hashMats(inWorld), probeHash,
                    static_cast<double>(ig.left), static_cast<double>(ig.right),
                    ip.legs.size(), ip.hands.size(), ip.armMids.size(), chainCount);
            }
            for (int si = 0; si < character.secondarySettleSteps; ++si) {
                character.pose = settleBase;
                // 把上一步的平移偏置**再施加回 pose**：offset_ 是解算器
                // 状态，写在 local[bone][3] 上；pose 被重置后，下一步的
                // ComputeWorld 就看不见它，碰撞检测于是永远在原地撞同一个
                // 深度（实测 0.0663 恒为不变，而 offset_ 已到 3.5 cm 上限）。
                // 角度不受影响——它们由 angle_ 从 settleBase 重新施加。
                for (int ci = 0; ci < gldx::RigChainKindCount; ++ci) {
                    const auto& ch = character.rig.chains[ci];
                    if (!character.rig.hasChain(static_cast<gldx::RigChainKind>(ci))) continue;
                    const auto& solv = character.chainSolvers[ci];
                    for (int j = 0; j < ch.count; ++j) {
                        const std::size_t bj = static_cast<std::size_t>(ch.bones[j]);
                        if (bj >= character.pose.size()) continue;
                        const glm::vec3& off = solv.OffsetAt(j);
                        if (glm::length(off) > 1e-7f) {
                            glm::vec4 t = character.pose[bj][3];
                            t.x += off.x; t.y += off.y; t.z += off.z;
                            character.pose[bj][3] = t;
                        }
                    }
                }
                std::vector<glm::mat4> smWorldSettle;
                model.skeleton().ComputeWorld(character.pose, model.Mat4(), smWorldSettle);
                for (int ci = 0; ci < gldx::RigChainKindCount; ++ci) {
                    const auto kind = static_cast<gldx::RigChainKind>(ci);
                    if (!character.rig.hasChain(kind)) continue;
                    if (std::getenv("GLDX_NO_SECONDARY")) continue;
                    // 摆腿信号必须按**结算中的姿态**重算。复用上一活动帧留下的
                    // 值会让同一个 --freeze-at 快照两次跑出不同的裙摆：那个帧的
                    // 相位每次运行都可能不同（实测 1697~14803 像素差异）。
                    if (kind == gldx::RigChainKind::Skirt) {
                        // 探针也按结算姿态重建：否则结算是"冻结姿态 + 上一活动帧
                        // 的探针"，结果仍取决于冻结前跑了多少帧。
                        const ClothProbes sp = BuildClothProbes(character, smWorldSettle);
                        // 胶囊碰撞：布面采样点 + 身体胶囊（含**手**那一段）。
                        // 与上面球探针并存，靠 `tuning.collision` 切换，便于 A/B。
                        character.chainSolvers[ci].SetColliders(BuildBodyCapsules(character, smWorldSettle));
                        character.chainSolvers[ci].SetSurface(character.chainSurface[ci]);
                        character.chainSolvers[ci].SetLegProbes(sp.legs, sp.legRadius);
                        for (std::size_t pi = 0; pi < sp.legRadii.size(); ++pi)
                            character.chainSolvers[ci].AddProbes({sp.legs[pi]}, sp.legRadii[pi]);
                        character.chainSolvers[ci].AddProbes(sp.hands, 0.048f);
                        for (std::size_t pi = 0; pi < sp.armMids.size(); ++pi)
                            character.chainSolvers[ci].AddProbes({sp.armMids[pi]}, 0.045f);
                        const GaitSwing sw = ComputeGaitSwing(character, smWorldSettle);
                        const bool gaitActive =
                            view.requestAction == Action::Walk ||
                            view.requestAction == Action::Run ||
                            view.requestAction == Action::CrouchWalk;
                        character.chainTune[ci].gaitSwingL = gaitActive ? sw.left : 0.0f;
                        character.chainTune[ci].gaitSwingR = gaitActive ? sw.right : 0.0f;
                    }
                    character.chainSolvers[ci].SetClock(static_cast<float>(view.clock));
                    character.chainSolvers[ci].Solve(
                        character.rig.chains[ci], character.pose, smWorldSettle,
                        model.restWorld(), character.chainTune[ci], kSecondaryStep);
                }
            }
            // 结算结束时 pose 里是"冻结姿态 + 最后一次角度"；下面那段常规
            // 二次运动还会再施加一次同样的角度（dt=0 只跳过积分、不跳过写回）。
            // 不还原就等于把同一份旋转乘两遍，裙摆比结算出来的更外翻。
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
        const ClothProbes probes = BuildClothProbes(character, smWorld);
        std::vector<glm::vec3> legPts = probes.legs;
        std::vector<float> legRads = probes.legRadii;
        const std::vector<glm::vec3>& handPts = probes.hands;
        const std::vector<glm::vec3>& armMidPts = probes.armMids;
        const float legRadius = probes.legRadius;

        // ---- 两侧大腿的前后摆幅（膝盖相对髋的前向位移，米）----
        //
        // 这是"走路时裙摆要动"的信号源。髋关节在这个原地走的 demo 里不平移，
        // 所以按探针邻近度加权得到的驱动量恒为 0（实测 0.000）；膝盖的位移
        // 才是真正在变的量。
        {
            const glm::mat4 hipM = smWorld[(std::size_t)character.rig.hips];
            const glm::vec3 fwdW = glm::normalize(glm::vec3(hipM[2]) * -1.0f +
                                                  glm::vec3(0.0f));   // 恒等于朝前
            (void)fwdW;
            // 用骨架的 restWorld 前向做参考：模型正面朝 -Z（与相机约定一致）。
            // 只有步态动作才下发摆腿信号。
            //
            // 坐姿/跪姿里膝盖是**前折**的，`knee - hip` 的前向分量很大（0.2~0.3 m），
            // 若照样下发，每片裙摆会被恒定推 0.6 rad 外翻，整条裙子翻成一个向上
            // 开的碗（用户截图就是这个）。摆动是步态的特征，不是姿态的特征。
            const bool gaitActive =
                view.requestAction == Action::Walk ||
                view.requestAction == Action::Run ||
                view.requestAction == Action::CrouchWalk;
            const GaitSwing swing = ComputeGaitSwing(character, smWorld);
            character.gaitSwingL = gaitActive ? swing.left : 0.0f;
            character.gaitSwingR = gaitActive ? swing.right : 0.0f;
            if (std::getenv("GLDX_GAITDBG")) {
                static int n = 0;
                if (n++ % 12 == 0)
                    std::fprintf(stderr, "[gait] L=%+.4f R=%+.4f\n",
                                 (double)character.gaitSwingL,
                                 (double)character.gaitSwingR);
            }
        }
        for (int ci = 0; ci < gldx::RigChainKindCount; ++ci) {
            const auto kind = static_cast<gldx::RigChainKind>(ci);
            if (!character.rig.hasChain(kind)) continue;
            if (std::getenv("GLDX_NO_SECONDARY")) continue;   // A/B switch
            // Only the skirt has legs inside it.
            if (kind == gldx::RigChainKind::Skirt) {
            // 胶囊碰撞：布面采样点 + 身体胶囊（含**手**那一段）。
            character.chainSolvers[ci].SetColliders(BuildBodyCapsules(character, smWorld));
            character.chainSolvers[ci].SetSurface(character.chainSurface[ci]);
                character.chainSolvers[ci].SetLegProbes(legPts, legRadius);
                for (std::size_t pi = 0; pi < legRads.size(); ++pi)
                    character.chainSolvers[ci].AddProbes({legPts[pi]}, legRads[pi]);
                // 手用小半径，而且**肩到肘**也要有探针：手往后摆时穿的是小臂，
                // 不是手腕那一点。
                character.chainSolvers[ci].AddProbes(handPts, 0.048f);
                for (std::size_t pi = 0; pi < armMidPts.size(); ++pi)
                    character.chainSolvers[ci].AddProbes({armMidPts[pi]}, 0.045f);
            }
            // 裙摆：把这一帧的摆腿信号下发（按左右分别给）。
            if (kind == gldx::RigChainKind::Skirt) {
                character.chainTune[ci].gaitSwingL = character.gaitSwingL;
                character.chainTune[ci].gaitSwingR = character.gaitSwingR;
            }
            if (std::getenv("GLDX_GAITDBG") && kind == gldx::RigChainKind::Skirt) {
                static int n3 = 0;
                if (n3++ % 12 == 0)
                    std::fprintf(stderr, "[tune] skirt count=%d gd=%.2f swL=%+.3f swR=%+.3f\n",
                                 character.rig.chains[ci].count,
                                 (double)character.chainTune[ci].gaitDrive,
                                 (double)character.chainTune[ci].gaitSwingL,
                                 (double)character.chainTune[ci].gaitSwingR);
            }
            // 呼吸相位跟着动画时钟走，不跟帧数走（见 ChainSolver::SetClock）。
            character.chainSolvers[ci].SetClock(static_cast<float>(view.clock));
            const gldx::ChainTuning& tk = character.chainTune[ci];
            character.chainSolvers[ci].Solve(character.rig.chains[ci], character.pose,
                                             smWorld, model.restWorld(), tk,
                                             character.secondaryDt);
        }
        // Burn one step of the frozen settle budget per frame.
        //
        // NOTE: the budget must be spent INSIDE one frame (see the loop above);
        // spreading it across frames makes the settle finish depend on the frame
        // rate, which is the same non-determinism this whole mechanism exists to
        // remove.
        if (character.secondarySettleSteps > 0) --character.secondarySettleSteps;
    }
}

}  // namespace anim
