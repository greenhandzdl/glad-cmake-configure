module;

#include "gldx/gmf.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>

module gldx;

namespace gldx {

namespace {

// How much of the root's motion a joint at this depth should feel. The tip of a chain
// moves MORE than its root for the same body motion (that is what makes a skirt flare
// when you turn), so the drive grows along the chain.
/**
 * How strongly a joint responds, by how DEEP it is along its own strand.
 *
 * This used to be `index / (count - 1)` over the FLATTENED chain. For the skirt that
 * chain is 8 panels x 3 joints concatenated, so the flattened index mixes two different
 * things: the panel number and the depth. Measured effect: panel 1 got gain 0.45-0.52
 * and panel 8 got 0.94-1.00 - the hem was visibly puffy on one side of the body and
 * skin-tight on the other, and it never converged because the two sides were being
 * driven by different strengths.
 *
 * `strandLength` is how many joints one strand has (3 for the skirt, 1 when the chain
 * is a single rope like the tail), so the gain now depends only on depth.
 */
inline float DepthGain(int index, int count, int strandLength) {
    if (count <= 1) return 1.0f;
    const int strand = (strandLength > 0) ? strandLength : count;
    if (strand <= 1) return 1.0f;
    const float u = static_cast<float>(index % strand) / static_cast<float>(strand - 1);
    return 0.45f + 0.55f * u;
}

// A spring step that cannot explode. The semi-implicit form (update omega, then angle)
// is stable for the stiffness ranges we use; the clamp is there because `dt` can spike
// on the first frames after load and an unbounded spring becomes a NaN fountain that
// takes the whole palette with it.
inline void StepSpring(float& angle, float& omega, float target, float stiffness,
                       float damping, float dt) {
    const float k = std::clamp(stiffness, 0.0f, 1.0f) * 60.0f;
    const float c = std::clamp(damping, 0.0f, 1.0f);
    omega += (target - angle) * k * dt;
    omega *= std::pow(c, dt * 60.0f);
    angle += omega * dt;
    // 0.6 rad (~34 deg) is well inside a skirt panel's real range and far short of
    // self-intersection; beyond that the lag reads as a glitch, not as fabric.
    angle = std::clamp(angle, -0.6f, 0.6f);
    if (std::abs(omega) < 1e-5f) omega = 0.0f;
}

}  // namespace

void ChainSolver::Reset(const RigProfile::RigChain& chain) {
    const std::size_t n = static_cast<std::size_t>(std::max(chain.count, 0));
    angle_.assign(n, glm::vec3(0.0f));
    omega_.assign(n, glm::vec3(0.0f));
    prevRootPos_.assign(n, glm::vec3(0.0f));
    // 差分历史必须一起清。
    //
    // 只清角度/角速度不够：`prevRootVel_` 是**上一帧的速度**，重置后第一次推进时
    // 它仍是旧值，于是 `acc = (vel - prevRootVel_)/dt` 凭空产生一个加速度（被限幅到
    // 40 m/s² 之后仍有 40）。结算循环跑 600 步，这个虚假加速度会一直推动布面，而
    // 旧速度取决于"冻结前跑了多少帧"——症状正是同一个快照两次跑出不同结果。
    prevRootVel_ = glm::vec3(0.0f);
    primed_ = false;
}

void ChainSolver::Solve(const RigProfile::RigChain& chain, std::vector<glm::mat4>& local,
                        const std::vector<glm::mat4>& world,
                        const std::vector<glm::mat4>& restWorld,
                        const ChainTuning& tuning, float dt) {
    // The whole point of making chains optional: an asset without a tail, a skirt or
    // hair simply has count == 0 here and pays nothing.
    if (!chain.present()) return;
    if (angle_.size() != static_cast<std::size_t>(chain.count))
        Reset(chain);
    // `dt == 0` means "do not advance", NOT "do nothing".
    //
    // The frame loop rebuilds the pose from the source every frame, then re-applies the
    // chains. Returning early here left the already-simulated angles un-written, so the
    // pose fell back to the source's rest shape and the cloth/hair/tail snapped to
    // zero deflection - measured as `maxDevFromRest 0.30 -> 0.000` between two
    // consecutive frames, and from outside as "identical to --off secondary" (0 differing
    // pixels). The settle pass was correct; the next frame undid it.
    //
    // A frozen clock is exactly this situation, so the apply path has to keep running
    // while the integrate path stops.
    const bool advance = dt > 0.0f;
    // 微动时钟跟着真实时间走（不是跟着姿势时间）——它就是"这具身体还活着"的那条时间轴。
    // 不再自己累加：见 SetClock() 的注释。调用方没设过时保持 0，呼吸就是常数相位。

    const int count = chain.count;

    // Root motion: how far the chain's base moved this frame, and how much it rotated.
    // Derived from the world matrices rather than from the pose source, because the
    // source does not know about ground lift / vertical shift - and a skirt that
    // ignores the character's vertical bob is the classic "detached cloth" look.
    const int rootBone = chain[0];
    if (rootBone < 0 || rootBone >= static_cast<int>(world.size())) return;

    const glm::vec3 rootPos(world[static_cast<std::size_t>(rootBone)][3]);
    const glm::vec3 rootUp = glm::normalize(glm::vec3(world[static_cast<std::size_t>(rootBone)][1]));

    if (!primed_) {
        for (int i = 0; i < count; ++i) prevRootPos_[static_cast<std::size_t>(i)] = rootPos;
        primed_ = true;
        return;   // no history -> nothing to lag behind yet
    }

    // ---- 每一片裙片的“朝外”必须从**身体中线**量，不能从 chain[0] 量 ----
    //
    // `chain[0]` 只是**第 1 片裙片的根**，不是身体轴：实测这具资产各片根部相对它的
    // 侧向偏移从 -0.071 m 到 +0.198 m。于是对面那几片的 `bonePos - chain[0]` 指向的是
    // **穿过身体**的方向，符号被分到错误的一侧——"整圈向中线收"会变成"一半收、一半
    // 撑开"。中线取各片**根关节**的水平重心：裙片根围成一圈，重心就是身体轴。单根链
    // （尾巴、头发）没有这种需求（`strandLength == 1`），重心退化成链自身，行为不变。
    glm::vec3 chainCenter = rootPos;
    glm::vec3 bodySide(0.0f, 0.0f, 1.0f);
    glm::vec3 bodyFwd(0.0f, 0.0f, -1.0f);
    {
        // Only chains made of SEVERAL strands have a "body axis" to find. A rope (hair,
        // tail, ear: strandLength == 1) has one strand, and the centroid of its joints
        // is somewhere down its own length - using that as the centre would silently
        // change how the rope reads. Those chains never opt into the per-strand terms
        // anyway (`tuck` is 0 for them), so the guard is defence in depth rather than a
        // behaviour change.
        const int strand = std::max(tuning.strandLength, 1);
        if (strand > 1 && count > strand) {
            glm::vec3 acc(0.0f);
            int roots = 0;
            for (int i = 0; i < count; i += strand) {
                const int b = chain[i];
                if (b < 0 || b >= static_cast<int>(world.size())) continue;
                acc += glm::vec3(world[static_cast<std::size_t>(b)][3]);
                ++roots;
            }
            if (roots > 1) chainCenter = acc / static_cast<float>(roots);
        }

        // 身体轴（side/fwd）取链**根骨**的世界旋转列。链根是 pelvis 的子级，所以它的
        // 朝向就是身体的朝向；用它比用 hips 自己更直接，也省掉一次"父级是谁"的假设。
        bodySide = glm::vec3(world[static_cast<std::size_t>(rootBone)][0]);
        bodyFwd  = glm::vec3(world[static_cast<std::size_t>(rootBone)][2]);
        const float sl = glm::length(bodySide);
        const float fl = glm::length(bodyFwd);
        if (!(sl > 1e-6f)) bodySide = glm::vec3(0.0f, 0.0f, 1.0f);
        else bodySide /= sl;
        if (!(fl > 1e-6f)) bodyFwd = glm::vec3(0.0f, 0.0f, -1.0f);
        else bodyFwd /= fl;
    }

    // Horizontal acceleration is the drive: a steady walk should leave the skirt
    // hanging, a sudden turn or a landing should swing it. Using raw velocity would
    // make it lean permanently backwards while walking, which looks like wind.
    const glm::vec3 delta = rootPos - prevRootPos_[0];
    const glm::vec3 up = rootUp;
    // `side`/`fwd` 用**身体轴**而不是从 (0,0,1) 推。
    glm::vec3 side = bodySide;
    glm::vec3 fwd = bodyFwd;
    const float sl = glm::length(side);
    const float fl = glm::length(fwd);
    if (!(sl > 1e-6f)) side = glm::normalize(glm::cross(up, glm::vec3(0.0f, 0.0f, 1.0f)));
    if (!(fl > 1e-6f)) fwd = glm::normalize(glm::cross(side, up));

    // 根的**速度**与**加速度**。
    //
    // 上面三个量用的还是每帧位移 `delta`：那是"每帧多少米"，本身带上了帧率
    // （120 Hz 与 60 Hz 差一倍），只是历史上按 120 Hz 调过来才显得能用。这里
    // 一并换成每秒量，惯性和帧率就脱钩了。
    // `advance` 决定"这一帧是不是真的过去了"。
    //
    // Solve 每帧会被调用很多次：冻结的前 kSettleSteps 步是一个循环里的几百次
    // `advance=false` 的迭代。若在那些迭代里也更新上一帧位置，速度就永远是
    // "当前帧减当前帧"= 0——惯性这些**差分**驱动会整体失效，而且失效得很隐蔽：
    // 画面只是"不动"，看起来像没接上。
    const float idt = 1.0f / std::max(dt, 1.0e-4f);
    const glm::vec3 vel = advance ? delta * idt : glm::vec3(0.0f);
    glm::vec3 acc = advance ? (vel - prevRootVel_) * idt : glm::vec3(0.0f);
    // 首帧/断电后重置时加速度会炸，限幅到 40 m/s²（约 4 g 的粗活）。
    if (glm::length(acc) > 40.0f) acc = glm::normalize(acc) * 40.0f;
    if (advance) prevRootVel_ = vel;
    const float accFwd = glm::dot(acc, fwd);
    const float accUp  = glm::dot(acc, up);

    const float leanFwd = glm::dot(delta, fwd);
    const float leanSide = glm::dot(delta, side);
    // Vertical motion drives the "flare" axis: landing pushes the hem out, jumping
    // pulls it in. This is the term that makes a jump read as a jump rather than the
    // character being teleported.
    const float liftAmount = glm::dot(delta, up);

    for (int i = 0; i < count; ++i) {
        const std::size_t j = static_cast<std::size_t>(i);
        const int bone = chain[i];
        if (bone < 0 || bone >= static_cast<int>(local.size())) continue;

        const float gain = DepthGain(i, count, tuning.strandLength);

        // Targets are expressed in the joint's own frame: `PoseRotation` takes a
        // world-space axis and folds it into the rest-local frame, so passing the
        // rig's axes here keeps this solver independent of the rig's handedness.
        glm::vec3 target(0.0f);
        target.x = -leanFwd * gain * 8.0f;             // pitch: lean back when moving fwd
        target.y = -leanSide * gain * 8.0f;            // yaw: swing to the outside of a turn
        target.z = -liftAmount * gain * 6.0f;          // roll: flare on vertical motion
        target += glm::vec3(tuning.gravity * gain, 0.0f, 0.0f);   // 常数偏置（见头文件）

        // ---- 惯性：布面滞后于根的加速度 ----
        //
        // 符号与 `leanFwd` 那条一致地取负：身体往前加速，布面往后甩。
        if (tuning.inertia != 0.0f)
            target.x -= accFwd * tuning.inertia * gain;
        if (tuning.inertiaZ != 0.0f)
            target.z -= accUp * tuning.inertiaZ * gain;

        // ---- 呼吸微动 ----
        //
        // 上面每一项都来自"根在动"。角色站着不动时它们全是 0，弹簧收敛到常数，链就
        // 彻底冻结了——头发/裙摆读作硬塑料。这里叠一个很慢很小的周期量，相位按束错开
        // （11 束头发不能同步摆），末端幅度更大。
        if (tuning.breathe > 0.0f) {
            const int strandLen = std::max(tuning.strandLength, 1);
            const float ph = clock_ * 6.2831853f * tuning.breatheHz;
            const float strandPhase = 0.9f * static_cast<float>(i % strandLen) +
                                      2.1f * static_cast<float>(i / strandLen);
            target.x += tuning.breathe * gain * std::sin(ph + strandPhase);
            target.z += tuning.breathe * gain * 0.75f * std::cos(ph * 0.77f + strandPhase * 1.7f);
        }
        // Static tuck, SIGNED PER PANEL.
        //
        // `target` is expressed about WORLD axes (see PoseRotation above), so a single
        // signed `tuck` rotates every panel the same way in world space - the whole skirt
        // leans to one side instead of closing toward the midline. Which way a panel has
        // to roll to move inward depends on which side of the body it hangs on, so the
        // sign comes from the panel's own lateral offset from the chain root.
        if (tuning.tuck != 0.0f) {
            // 侧向距离要从**身体中线**量（见上面 chainCenter 的注释）。从 chain[0]
            // 量时，对面那几片的 lateral 符号是错的，"整圈向中线收"变成"一半收、
            // 一半撑开"。
            const glm::vec3 sideAxis = glm::normalize(glm::vec3(world[chain[0]][0]));
            const float lateral = glm::dot(glm::vec3(world[j][3]) - chainCenter, sideAxis);
            const float tuckSign = (lateral >= 0.0f) ? 1.0f : -1.0f;
            // 幅度随"离中线多远"变化。
            //
            // 这具资产的裙片挂点本身就是歪的：量出来的根部半径一侧 +0.198 m、另一侧
            // 只有 -0.071 m。等幅度内收救不了这种偏置——宽的一侧还是垂得更远。按
            // 侧向距离加权之后，宽侧被收得更多，裙摆的重心才回到中线附近。
            const float tuckScale =
                std::clamp(std::abs(lateral) / 0.16f, 0.25f, 1.75f);
            target.z += tuning.tuck * gain * tuckSign * tuckScale;
        }

        if (advance) {
            StepSpring(angle_[j].x, omega_[j].x, target.x, tuning.stiffness, tuning.damping, dt);
            StepSpring(angle_[j].y, omega_[j].y, target.y, tuning.stiffness, tuning.damping, dt);
            StepSpring(angle_[j].z, omega_[j].z, target.z, tuning.stiffness, tuning.damping, dt);
        }

        // ---- 本节的偏转矩阵 ----
        //
        // 三个小角在关节局部系里复合。阶数在原理上影响结果，但在 0.6 rad 的夹紧下
        // 误差低于 12 片裙摆能分辨的量级。写回是局部矩阵右乘本节偏转。
        glm::mat4 rot(1.0f);
        rot = glm::rotate(rot, angle_[j].x, glm::vec3(1.0f, 0.0f, 0.0f));
        rot = glm::rotate(rot, angle_[j].y, glm::vec3(0.0f, 1.0f, 0.0f));
        rot = glm::rotate(rot, angle_[j].z, glm::vec3(0.0f, 0.0f, 1.0f));
        local[static_cast<std::size_t>(bone)] = local[static_cast<std::size_t>(bone)] * rot;
    }

    if (advance) {
        prevRootPos_[0] = rootPos;
    }
}

}  // namespace gldx
