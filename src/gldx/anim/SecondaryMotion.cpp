module;

#include <cstdlib>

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
    offset_.assign(n, glm::vec3(0.0f));
    prevRootPos_.assign(n, glm::vec3(0.0f));
    // 差分历史必须一起清。
    //
    // 只清角度/角速度不够：`prevRootVel_` ���**上一帧的速度**，重置后第一次推进时
    // 它仍是旧值，于是 `acc = (vel - prevRootVel_)/dt` 凭空产生一个加速度（被限幅到
    // 40 m/s² 之后仍有 40）。结算循环跑 600 步，这个虚假加速度会一直推动布面，而
    // 旧速度取决于"冻结前跑了多少帧"——症状正是同一个快照两次跑出不同结果。
    prevRootVel_ = glm::vec3(0.0f);
    prevProbePos_.clear();
    primed_ = false;
}

void ChainSolver::Solve(const RigProfile::RigChain& chain, std::vector<glm::mat4>& local,
                        const std::vector<glm::mat4>& world,
                        const std::vector<glm::mat4>& restWorld,
                        const ChainTuning& tuning, float dt) {
    // The whole point of making chains optional: an asset without a tail, a skirt or
    // hair simply has count == 0 here and pays nothing.
    if (!chain.present()) return;
    if (angle_.size() != static_cast<std::size_t>(chain.count) ||
        offset_.size() != angle_.size())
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
    const int strandLenDbg = tuning.strandLength;

    // Root motion: how far the chain's base moved this frame, and how much it rotated.
    // Derived from the world matrices rather than from the pose source, because the
    // source does not know about ground lift / vertical shift - and a skirt that
    // ignores the character's vertical bob is the classic "detached cloth" look.
    const int rootBone = chain[0];
    if (rootBone < 0 || rootBone >= static_cast<int>(world.size())) return;

    glm::vec3 rootPos(world[static_cast<std::size_t>(rootBone)][3]);
    glm::vec3 rootUp = glm::normalize(glm::vec3(world[static_cast<std::size_t>(rootBone)][1]));

    if (!primed_) {
        for (int i = 0; i < count; ++i) prevRootPos_[static_cast<std::size_t>(i)] = rootPos;
        prevRootUp_ = rootUp;
        primed_ = true;
        return;   // no history -> nothing to lag behind yet
    }

    // ---- 每一片裙片的“朝外”必须从**身体中线**量，不能从 chain[0] 量 ----
    //
    // `chain[0]` 只是**第 1 片裙片的根**，不是身体轴：实测这具资产各片根部相对它的
    // 侧向偏移从 -0.071 m 到 +0.198 m。于是对面那几片的 `bonePos - chain[0]` 指向的是
    // **穿过身体**的方向，`sideSign` 被分到错误的一侧——相邻两片于是拿到方向相反的
    // 摆腿信号，它们共享的那一圈三角形被拉成一道“撕开的翻片”（用户看到的就是这个，
    // 与蒙皮权重无关：`GLDX_NO_SECONDARY=1` 时同一帧的裙摆是完整的锥面）。
    //
    // 中线取各片**根关节**的水平重心：裙片根围成一圈，重心就是身体轴。单根链（尾巴、
    // 头发）没有这种需求（`strandLength == 1`），重心退化成链自身，行为不变。
    glm::vec3 chainCenter = rootPos;
    glm::vec3 bodySide(0.0f, 0.0f, 1.0f);
    glm::vec3 bodyFwd(0.0f, 0.0f, -1.0f);
    {
        // Only chains made of SEVERAL strands have a "body axis" to find. A rope (hair,
        // tail, ear: strandLength == 1) has one strand, and the centroid of its joints
        // is somewhere down its own length - using that as the centre would silently
        // change how the rope reads. Those chains never opt into the per-strand terms
        // anyway (`tuck` and `gaitDrive` are 0 for them), so the guard is defence in
        // depth rather than a behaviour change.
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
        if (rootBone >= 0 && rootBone < static_cast<int>(world.size())) {
            bodySide = glm::vec3(world[static_cast<std::size_t>(rootBone)][0]);
            bodyFwd  = glm::vec3(world[static_cast<std::size_t>(rootBone)][2]);
            const float sl = glm::length(bodySide);
            const float fl = glm::length(bodyFwd);
            if (!(sl > 1e-6f)) bodySide = glm::vec3(0.0f, 0.0f, 1.0f);
            else bodySide /= sl;
            if (!(fl > 1e-6f)) bodyFwd = glm::vec3(0.0f, 0.0f, -1.0f);
            else bodyFwd /= fl;
        }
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
    // "当前帧减当前帧"= 0——探针拖拽、惯性这些**差分**驱动会整体失效，而且失效得
    // 很隐蔽：画面只是"不动"，看起来像没接上。
    const float idt = 1.0f / std::max(dt, 1.0e-4f);
    const glm::vec3 vel = advance ? delta * idt : glm::vec3(0.0f);
    glm::vec3 acc = advance ? (vel - prevRootVel_) * idt : glm::vec3(0.0f);
    // 首帧/断电后重置时加速度会炸，限幅到 40 m/s²（约 4 g 的粗活）。
    if (glm::length(acc) > 40.0f) acc = glm::normalize(acc) * 40.0f;
    if (advance) prevRootVel_ = vel;
    const float accFwd = glm::dot(acc, fwd);
    const float accUp  = glm::dot(acc, up);

    // ---- 探针速度：腿扫过时把布"拖"着走 ----
    //
    // 探针只被用来"推开"布，所以腿一旦离开半径，布立刻回位，中间那段什么都没有。
    // 加上速度项之后，腿扫过的整个过程布都被拖着，走过去以后再由弹簧摆回来——
    // 一步一次可见摆动，方向跟着腿走。
    std::vector<glm::vec3> probeVel(legPoints_.size(), glm::vec3(0.0f));
    if (tuning.probeDrag != 0.0f && advance) {
        if (prevProbePos_.size() != legPoints_.size()) {
            prevProbePos_.assign(legPoints_.size(), glm::vec3(0.0f));
            for (std::size_t pi = 0; pi < legPoints_.size(); ++pi)
                prevProbePos_[pi] = legPoints_[pi];
        }
        if (std::getenv("GLDX_PROBEDBG")) {
            static int n = 0;
            if (n++ % 20 == 0)
                std::fprintf(stderr, "[probe] n=%zu prev0=(%.3f,%.3f,%.3f) cur0=(%.3f,%.3f,%.3f)\n",
                             legPoints_.size(), (double)prevProbePos_[0].x,
                             (double)prevProbePos_[0].y, (double)prevProbePos_[0].z,
                             (double)legPoints_[0].x, (double)legPoints_[0].y,
                             (double)legPoints_[0].z);
        }
        for (std::size_t pi = 0; pi < legPoints_.size(); ++pi) {
            glm::vec3 v = (legPoints_[pi] - prevProbePos_[pi]) * idt;
            if (glm::length(v) > 30.0f) v = glm::normalize(v) * 30.0f;   // 传送/切动作时别炸
            probeVel[pi] = v;
            prevProbePos_[pi] = legPoints_[pi];
        }
    }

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

        // ---- 步态驱动：前片跟前面的腿，后片跟后面的腿 ----
        //
        // **直接叠加到关节角度**，不走弹簧。理由：`StepSpring` 的固有频率上限是
        // `sqrt(1.0*60)=7.7 rad/s`（约 1.2 Hz），而步频约 1 Hz —— 弹簧跟这种周期性
        // 目标只会严重衰减（实测目标 ±0.6 rad、弹簧只出 ±0.08 rad，画面上就是
        // "裙子还是没动"）。摆动是**确定性信号**，直接给；二次响应才留给弹簧。
        float gaitAngleX = 0.0f;
        float gaitAngleZ = 0.0f;
        if (tuning.gaitDrive != 0.0f) {
            const glm::vec3 outw = glm::vec3(world[bone][3]) - chainCenter;
            glm::vec3 outh(outw.x, 0.0f, outw.z);
            const float olen = glm::length(outh);
            if (olen > 1.0e-4f) {
                outh /= olen;
                // 左右**平滑**混合，不在中线硬切。
                //
                // 原来是 `sideSign >= 0 ? L : R`：中线两侧相邻的两片拿到方向相反的
                // 摆腿信号，一块布片被往左推、紧挨着的那片被往右推，中间那圈三角形
                // 就是那道撕开的翻片。腿是原地交替摆的，所以两片真正该拿的是**各自
                // 那条腿**的量，而正前方/正后方那一片离两条腿一样远——混合到平均值
                // 才是它该有的响应。
                const float lat = glm::dot(outh, side);            // +1 右侧, -1 左侧
                // 线性过渡跨**整个**侧向轴，而不是一格窗口。窗口越窄，正前方/正后方
                // 相邻的两片越接近"一片全左、一片全右"——那正是翻片的来源。实测这具
                // 资产正前两片的 lat 是 -0.55/+0.56，窗口 0.35 时它们仍各拿满幅，
                // 摆腿角差 0.27 rad；线性混合后降到 0.55 倍摆幅。
                const float wl = glm::clamp(0.5f + 0.5f * lat, 0.0f, 1.0f);
                const float sw = tuning.gaitSwingL * wl + tuning.gaitSwingR * (1.0f - wl);
                const float fwdFactor = glm::dot(outh, fwd);       // +1 正前, -1 正后
                // 前片逆着腿的方向往前推、后片跟着往后：用 fwdFactor 加权即可。
                gaitAngleX = tuning.gaitDrive * gain * sw * (0.55f + 0.45f * fwdFactor);
                // 侧向的“张开”同样按侧向分量连续化（原来乘 ±1，在中线上是阶跃）。
                const float latSign = glm::clamp(lat * 2.5f, -1.0f, 1.0f);
                gaitAngleZ = tuning.gaitDrive * 0.20f * gain * sw * std::abs(sw) * latSign;
                if (std::getenv("GLDX_SKIRTDRIVE") != nullptr && tuning.strandLength > 1 &&
                    (i % tuning.strandLength) == 0) {
                    std::fprintf(stderr,
                                 "[drive] panel=%2d bone=%3d lat=%+.2f fwd=%+.2f sw=%+.4f "
                                 "gx=%+.3f gz=%+.3f spring=(%+.3f,%+.3f,%+.3f)\n",
                                 i / tuning.strandLength, bone, (double)lat,
                                 (double)fwdFactor, (double)sw,
                                 (double)gaitAngleX, (double)gaitAngleZ,
                                 (double)angle_[j].x, (double)angle_[j].y,
                                 (double)angle_[j].z);
                }
            }
        }

        // ---- 探针拖拽：离该关节最近的几个探针，按接近程度加权 ----
        if (tuning.probeDrag != 0.0f && !legPoints_.empty()) {
            glm::vec3 drag(0.0f);
            float wsum = 0.0f;
            for (std::size_t pi = 0; pi < legPoints_.size(); ++pi) {
                const float d = glm::distance(glm::vec3(world[bone][3]), legPoints_[pi]);
                const float reach = std::max(legRadii_[pi], 1e-3f) * 3.0f;   // 影响半径 = 3 倍探针半径
                const float w = std::clamp(1.0f - d / reach, 0.0f, 1.0f);
                if (w <= 0.0f) continue;
                drag += probeVel[pi] * w;
                wsum += w;
            }
            if (wsum > 1e-4f) drag /= wsum;
            if (std::getenv("GLDX_PROBEDBG")) {
                static int n2 = 0;
                if (n2++ % 20 == 0)
                    std::fprintf(stderr, "[drag] pd=%.3f wsum=%.3f drag=(%.3f,%.3f,%.3f)\n",
                                 (double)tuning.probeDrag, (double)wsum, (double)drag.x,
                                 (double)drag.y, (double)drag.z);
            }
            target.x -= glm::dot(drag, fwd) * tuning.probeDrag * gain;
            target.z -= glm::dot(drag, up) * tuning.probeDrag * 0.6f * gain;
        }

        // ---- 惯性：布面滞后于根的加速度 ----
        //
        // 符号与 `leanFwd` 那条一致地取负：身体往前加速，布面往后甩。
        if (tuning.inertia != 0.0f)
            target.x -= accFwd * tuning.inertia * gain;
        if (tuning.inertiaZ != 0.0f)
            target.z -= accUp * tuning.inertiaZ * gain;

        // ---- 呼吸微动 ----
        //
        // 上面每一项都来自"根在动"或"腿在推"。角色站着不动时它们全是 0，弹簧收敛
        // 到常数，链就彻底冻结了——头发/裙摆读作硬塑料。这里叠一个很慢很小的周期量，
        // 相位按束错开（11 束头发、8 片裙摆不能同步摆），末端幅度更大。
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
            // 与摆腿信号同一个理由：侧向距离要从**身体中线**量（见上面 chainCenter
            // 的注释）。从 chain[0] 量时，对面那几片的 lateral 符号是错的，"整圈向
            // 中线收"变成"一半收、一半撑开"。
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

        // ---- cloth-vs-leg push ----
        //
        // Each joint is pushed AWAY from the nearest leg point, by how much the leg is
        // inside it. This is what makes the hem hug the leg when it is close and swing
        // out when the leg pushes through - without it the cloth only follows the root's
        // acceleration and a walking leg simply intersects it.
        //
        // Applied on the two axes the joint can actually move in (x = pitch, z = roll);
        // the yaw axis is left to the turn response. The sign comes from the geometry so
        // no per-asset handedness is assumed.
        if (!legPoints_.empty() && legRadius_ > 0.0f) {
            const glm::vec3 jointPos(world[j][3]);
            glm::vec3 push(0.0f);
            float pushDepth = 0.0f;
            for (std::size_t pi = 0; pi < legPoints_.size(); ++pi) {
                const glm::vec3& lp = legPoints_[pi];
                const float radius = pi < legRadii_.size() ? legRadii_[pi] : legRadius_;
                if (radius <= 0.0f) continue;
                const glm::vec3 away = jointPos - lp;
                const float dist = glm::length(away);
                if (dist < 1e-5f || dist >= radius) continue;
                // How deep the leg is inside this joint, as a 0..1 fraction of the radius.
                const float depth = (radius - dist) / radius;
                push += glm::normalize(away) * depth;
                pushDepth += depth;
            }
            // 强度必须**正比于穿透深度**。
            //
            // 这里原来写的是 `glm::normalize(push)` 之后再取 `glm::length(push)`——
            // 归一化之后长度恒为 1，于是 mag 恒等于 1：任何一个探针只要进到半径内，
            // 不管只擦到边缘还是深深插进去，都会触发满强度 0.9 rad 的一推。画面上
            // 就是"手/腿一挨到裙摆，整片布猛地鼓开"，紧接着因为布已经鼓走、只剩
            // 弹簧滞后，腿前摆和手后摆就直接从裙面穿出去。
            //
            // 改成累加**深度**而不是累加方向：浅接触给一点点推，深穿透才给满力。
            if (pushDepth > 1e-5f) {
                push = glm::normalize(push);
                // 深度用 sqrt 而不是线性：浅接触也要给一点推，否则"刚好擦到"的腿/手
                // 会让布面完全不动、直接穿过去；深穿透时又能到满力。
                const float mag = std::min(std::sqrt(std::min(pushDepth, 1.0f)) * 1.15f, 1.0f);
                // 上限 2.2 rad：短裙 + 大幅摆腿时，0.9 rad 的布面偏转不足以让下摆
                // 骑到大腿外面，腿就从下摆边缘切出去（实测 walk 相位 0.45 仍有 3.7 cm）。
                target.x += push.x * mag * 2.2f;
                target.z += push.z * mag * 2.2f;
            }
        }

        if (std::getenv("GLDX_SOLVERDBG") && i == 2 && count > 20) {
            static int n = 0;
            if (n++ % 12 == 0)
                std::fprintf(stderr,
                             "[solver] count=%d gd=%.2f tip target=(%+.3f,%+.3f,%+.3f) angle=(%+.3f,%+.3f,%+.3f)\n",
                             count, (double)tuning.gaitDrive,
                             (double)target.x, (double)target.y, (double)target.z,
                             (double)angle_[j].x, (double)angle_[j].y, (double)angle_[j].z);
        }
        if (advance) {
            StepSpring(angle_[j].x, omega_[j].x, target.x, tuning.stiffness, tuning.damping, dt);
            StepSpring(angle_[j].y, omega_[j].y, target.y, tuning.stiffness, tuning.damping, dt);
            StepSpring(angle_[j].z, omega_[j].z, target.z, tuning.stiffness, tuning.damping, dt);
        }


        // ---- 本节的偏转矩阵：**碰撞采样也要用它** ----
        //
        // 三个小角在关节局部系里复合。阶数在原理上影响结果，但在 0.6 rad 的夹紧下
        // 误差低于 12 片裙摆能分辨的量级。
        //
        // 关键：这一段必须放在碰撞**之前**。碰撞要评估"布面点现在在哪"，而布面点
        // 已经被 `angle_` 推离了基准姿态；早期版本拿 `world`（结算基准的世界矩阵）
        // 去评估，等于碰撞**看不见自己上一轮推出去的结果**——600 步都在同一个未偏转
        // 的点上重复推，一直推到角度上限为止，于是 run 在 f=0.5 仍穿 7.8 cm。
        glm::mat4 rot(1.0f);
        // 直接叠加的步态角也必须限幅：它绕过了 `StepSpring` 里那道 0.6 rad 的夹紧，
        // 不限的话极端姿态下裙片会翻过去（碗状）。
        // 碰撞是否改过这一节的角度 —— 决定写回前要不要重建 `rot`（见写回处）。
        bool angleChangedByCollision = false;
        const float gx = std::clamp(angle_[j].x + gaitAngleX, -0.6f, 0.6f);
        rot = glm::rotate(rot, gx, glm::vec3(1.0f, 0.0f, 0.0f));
        rot = glm::rotate(rot, angle_[j].y, glm::vec3(0.0f, 1.0f, 0.0f));
        rot = glm::rotate(rot, angle_[j].z + gaitAngleZ, glm::vec3(0.0f, 0.0f, 1.0f));

        // ---- 胶囊碰撞：在**布面采样点**上判穿透，位置约束折回角度 ----
        //
        // 与上面那段「球探针推关节」的区别，每一条都是原来算错的地方：
        //
        //  1. **检测位置**：量的是布面点（骨骼世界矩阵 * 静态偏移），不是关节原点。
        //  2. **碰撞体**：胶囊包住整段肢体，而不是球。手尤其明显——旧探针对手只有
        //     2 个点、半径 4.8 cm，而手掌本身就接近 9 cm 宽，手几乎从不推动布面。
        //  3. **采样密度**：一根骨负责的布面是一片**斑块**，所以铺 4~9 个小点，
        //     每点半径只是布料余量。早期版本用「一个点 + 斑块尺寸做半径」，结果
        //     每个点都和身体相撞（实测 depth 0.7~1.3 m），整圈裙摆被卷到腰上。
        //  4. **响应**：位置约束直接投影到角度（PBD），不是加进 `target` 再走弹簧。
        if (advance && tuning.collision != 0 && !colliders_.empty()) {
            // 手部碰撞诊断：打印每一根手胶囊对每一片裙片的穿透深度。
            // 只开在 `GLDX_HANDDBG`，避免噪音。
            if (std::getenv("GLDX_HANDDBG")) {
                for (std::size_t ci = 0; ci < colliders_.size(); ++ci) {
                    const Capsule& cap = colliders_[ci];
                    if (!(cap.radius > 0.055f)) continue;   // 只打印手胶囊
                    for (int i2 = 0; i2 < count; ++i2) {
                        const std::size_t j2 = (std::size_t)i2;
                        const int bone2 = chain[i2];
                        if (bone2 < 0 || (std::size_t)bone2 >= world.size()) continue;
                        const glm::mat4 wm2 = world[(std::size_t)bone2] * rot;
                        for (const SurfaceSample& s : surface_) {
                            if (s.joint != i2) continue;
                            const glm::vec3 surf2 = glm::vec3(wm2 * glm::vec4(s.offset, 1.0f));
                            const CapsuleHit hh = ClothVsCapsule(surf2, cap, s.radius);
                            if (hh.hit && hh.depth > 0.001f) {
                                std::fprintf(stderr,
                                    "[handdbg] cap#%zu r=%.3f joint=%d bone=%d depth=%.4f "
                                    "surf=(%.3f,%.3f,%.3f) capA=(%.3f,%.3f,%.3f) capB=(%.3f,%.3f,%.3f)\n",
                                    ci, (double)cap.radius, i2, bone2, (double)hh.depth,
                                    (double)surf2.x, (double)surf2.y, (double)surf2.z,
                                    (double)cap.a.x, (double)cap.a.y, (double)cap.a.z,
                                    (double)cap.b.x, (double)cap.b.y, (double)cap.b.z);
                            }
                        }
                    }
                }
            }
            // 一根骨有 4~9 个采样点，但**每次 Solve 只施加一次修正**（多施加会互相顶掉）。
            // 选哪一个？必须选**穿透最深**的那个：早期版本在第一个命中的点上就 `break`，
            // 于是同一根骨永远只有「遍历序里第一个点」被处理，其余 8 个点排不上队——
            // 实测 walk/sit 的下摆仍残留 1.4~1.7 cm 穿透。按深度选点后，600 步结算会
            // 逐个把最深的地方顶出去，收敛到整片都清干净。
            const std::size_t jj = static_cast<std::size_t>(i);
            // 把所有穿透采样点的**角度修正求平均**再施加一次。
            //
            // 只取最深的那一个（上一版）虽然把 walk/sit 清干净了，但会让一片布在
            // 单点上猛地鼓起——座姿/蹲姿能看见一道被顶起的翻边。平均能把这股力摊到
            // 整片斑点区域上：相邻面板之间、同片的不同采样点之间都会被平滑，
            // 而总修正量不变（求平均，不是求和）。
            // 选择策略（A/B）：默认深度加权平均；`GLDX_COLLDEEPEST=1` 退回「只取最深点」。
            // 这个开关存在的原因：文档 §11 记的「平均能摊平、总修正量不变」是个**未测的
            // 说法**，而实测默认路径下 walk 的 hem 从 +0.0085 退到 −0.0359。要判断是
            // 平均稀释了最深的接触、还是别的改动，只能让两条路径在同一批相位上对跑。
            const bool deepestOnly = [] {
                const char* e = std::getenv("GLDX_COLLDEEPEST");
                return e != nullptr && e[0] == '1';
            }();
            // 松弛系数：每步只施加「还差多少」的一部分。
            //
            // 这一步**必须**小于 1。碰撞在 StepSpring 之后直接改 `angle_`，而弹簧每步
            // 又会把角度拉回 `target`；两者交替、没有阻尼时，碰撞只要每步都要求「完全
            // 推出去」，平衡点就会停在夹紧上限 ±0.6 rad —— 而转过那个量之后，同样的
            // 旋转反而把下摆带进身体里（转动不是线性的，推过头会绕回来）。实测症状正是
            // 「碰撞开着比关着更穿」：walk f=0.4 −0.0359 vs 关掉 +0.0328。
            // 清速度**默认关**：实测它把 walk f=0.4 从 −0.0359 推到 −0.0591、run f=2.0
            // 从 −0.0362 推到 −0.0904（虽然 sit 变好）。清掉 omega 会让弹簧失去阻尼、
            // 只能靠 target 重新建立速度，振荡更大。留着开关是因为它对 sit 有效，
            // 上面那个"按深度自适应"的结论就是从这组数据里读出来的。
            const bool killOmegaOnCorrection = [] {
                const char* e = std::getenv("GLDX_COLLOMEGA");
                return e != nullptr && e[0] == '1';   // 默认关
            }();
            // 松弛系数（浅穿透时的上限）。**按深度自适应**，而不是一个常数。
            //
            // 实测两个方向都错：
            //   · 满强度（r=1.0）：walk f=0.4 −0.0359、run f=2.0 −0.0362 —— 浅穿透被
            //     一路推过界，转过去之后下摆反而进了身体；
            //   · 一律减弱（r=0.35）：walk/run 干净了，但 sit 从 −0.0016 退到 −0.0304 ——
            //     深穿透需要满力，稀释就推不出来。
            // 所以力度跟**最深穿透**走：pe<2 cm 时用 `relaxMin`，pe≥5 cm 时满力，中间线性。
            // 这也是比例控制的常规做法：误差大就给全量修正，误差小就只修一部分。
            const float relaxMin = [] {
                const char* e = std::getenv("GLDX_COLLRELAX");
                const float v = (e && *e) ? static_cast<float>(std::atof(e)) : 0.35f;
                return std::clamp(v, 0.0f, 1.0f);
            }();
            const bool relaxAdaptive = [] {
                const char* e = std::getenv("GLDX_COLLADAPT");
                return e == nullptr || e[0] != '0';   // 默认自适应；=0 退回常数
            }();
            auto relaxFor = [relaxMin, relaxAdaptive](float deepest) {
                if (!relaxAdaptive) return relaxMin;
                const float u = std::clamp((deepest - 0.02f) / 0.03f, 0.0f, 1.0f);
                return relaxMin + (1.0f - relaxMin) * u;
            };
            glm::vec3 corrSum(0.0f);
            float depthSum = 0.0f;
            float maxDepth = 0.0f;
            glm::vec3 maxCorr(0.0f);
            glm::mat4 maxWm(1.0f);
            glm::vec3 maxPushWorld(0.0f);
            glm::vec3 maxLever(0.0f);
            glm::mat4 bestWm(1.0f);
            bool haveBest = false;
            for (const SurfaceSample& s : surface_) {
                if (s.joint != i) continue;
                // **`world` 是按骨骼索引排的，`s.joint` 是链内序号**——两者不是一回事。
                // 这里曾经直接写 `world[jj]`，于是所有采样点都在用 hips/spine/… 的世界
                // 矩阵求值，位置完全错位：布面点根本没落在布上，碰撞自然起不了作用
                // （实测：把手胶囊关掉，画面**逐字节不变**）。必须先换成 `chain[jj]`。
                const int boneOfSample = chain[s.joint];
                if (boneOfSample < 0 ||
                    static_cast<std::size_t>(boneOfSample) >= world.size()) continue;
                // 用**已偏转**的世界矩阵评估布面点：world * rot 就是
                // "parentWorld * local * rot"，与末尾的写回一致（见上面 rot 的注释）。
                const glm::mat4 wm = world[static_cast<std::size_t>(boneOfSample)] * rot;
                const glm::vec3 jointPos(wm[3]);
                const glm::vec3 surf = glm::vec3(wm * glm::vec4(s.offset, 1.0f));
                // 这条采样点对**所有**胶囊取最深的一次（两个胶囊从相反方向同时压进来时
                // 累加方向会互相抵消，布面于是停在被穿过去的位置）。
                float depth = 0.0f;
                glm::vec3 pushThis(0.0f);
                for (const Capsule& cap : colliders_) {
                    const CapsuleHit hit = ClothVsCapsule(surf, cap, s.radius);
                    if (!hit.hit || hit.depth <= depth) continue;
                    depth = hit.depth;
                    pushThis = hit.normal * hit.depth;
                }
                if (!(depth > 0.0f)) continue;   // 这个采样点没撞上
                // 每个采样点各自算一次「绕本节原点转多少能把这点推出去」，然后按
                // **穿透深度加权平均**后施加一次：深处权重大、浅处小。
                // 单纯取最深那一个会让一片布在单点上鼓起（坐姿能看见翻边）；
                // 单纯取平均又把最深的接触稀释掉（跳跃起跳段穿深 8 cm）。
                // 深度权重把力摊平的同时保留"哪里深哪里多推"的物理直觉。
                const glm::vec3 lever = surf - jointPos;
                const glm::vec3 corrOne =
                    PushToAngularCorrection(lever, pushThis, tuning.collisionMaxRad);
                corrSum += depth * corrOne;
                depthSum += depth;
                if (depth > maxDepth) {
                    maxDepth = depth;
                    maxCorr = corrOne;
                    maxWm = wm;
                    maxPushWorld = pushThis;      // 世界空间的推出量（用于平移兜底）
                    maxLever = surf - jointPos;   // 该点到本节原点的杠杆臂
                }
                bestWm = maxWm;   // always deepest-hit, not last-hit
                haveBest = true;
            }
            if (haveBest && (deepestOnly ? maxDepth > 1e-6f : depthSum > 1e-6f)) {
                const glm::vec3 corr =
                    (deepestOnly ? maxCorr : corrSum / depthSum) * relaxFor(maxDepth);
                if (deepestOnly) bestWm = maxWm;
                // 世界轴的修正折进骨骼局部系（`angle_` 按局部 X/Y/Z 施加），只取旋转部分。
                const glm::mat3 basis = glm::mat3(bestWm);
                const float sx = glm::length(basis[0]);
                const float sy = glm::length(basis[1]);
                const float sz = glm::length(basis[2]);
                if ((sx > 1e-6f) && (sy > 1e-6f) && (sz > 1e-6f)) {
                    const glm::mat3 rotOnly(basis[0] / sx, basis[1] / sy, basis[2] / sz);
                    // **必须夹紧**：碰撞修正绕过了 `StepSpring` 那道 0.6 rad 夹紧，而结算
                    // 循环跑 600 步，不夹的话 yaw 会一路缠上去。
                    angle_[jj] = glm::clamp(angle_[jj] + glm::transpose(rotOnly) * corr,
                                           glm::vec3(-0.6f), glm::vec3(0.6f));
                    angleChangedByCollision = true;
                    // 约束投影**不能注入速度**。
                    //
                    // 碰撞是直接改 `angle_`（位置）的，而 `omega_`（速度）还记着"撞上
                    // 之前"的状态。下一步 `StepSpring` 会算 `omega += (target-angle)*k*dt`，
                    // 把这个位置跳变读成一个巨大的速度，然后下一步再把角度甩过去 —— 振荡。
                    // 振荡一旦把角度顶到 ±0.6 的夹紧，同样的旋转反而把下摆带**进**身体：
                    // 这就是"碰撞开着比关着更穿"（walk f=0.4 −0.0359 vs 关 +0.0328）的来源。
                    // PBD 里投影完要重算速度，这里最简单且正确的近似是把这一节的速度清掉。
                    if (killOmegaOnCorrection) omega_[jj] = glm::vec3(0.0f);
                    if (std::getenv("GLDX_HANDDBG") && maxDepth > 0.005f) {
                        static int n4 = 0;
                        if (n4++ % 40 == 0)
                            std::fprintf(stderr,
                                "[corr] joint=%d depth=%.4f relax=%.2f |corr|=%.5f "
                                "angle=(%+.3f,%+.3f,%+.3f)\n",
                                i, (double)maxDepth, (double)relaxFor(maxDepth),
                                (double)glm::length(glm::transpose(rotOnly) * corr),
                                (double)angle_[jj].x, (double)angle_[jj].y,
                                (double)angle_[jj].z);
                    }
                }
                
                // 碰撞改过 `angle_` 之后，`bestWm` 还带着碰撞前的 `rot`。把它同步到
                // 新 rot：`bestWm_new = bestWm * rot_new * inverse(rot_old)`，这样碰撞修正
                // 折回局部系时用的是**同一个 rot**，不会出现"碰撞用了新 angle，写回却按旧
                // angle 算 basis"的错位。
                if (angleChangedByCollision) {
                    const float gx2 = std::clamp(angle_[j].x + gaitAngleX, -0.6f, 0.6f);
                    const glm::mat4 rotOld = rot;
                    rot = glm::mat4(1.0f);
                    rot = glm::rotate(rot, gx2, glm::vec3(1.0f, 0.0f, 0.0f));
                    rot = glm::rotate(rot, angle_[j].y, glm::vec3(0.0f, 1.0f, 0.0f));
                    rot = glm::rotate(rot, angle_[j].z + gaitAngleZ, glm::vec3(0.0f, 0.0f, 1.0f));
                    // Update bestWm to reflect the new rot. bestWm = worldBone * rotOld, so
                    // bestWm * rot * inverse(rotOld) gives worldBone * rot (the new one).
                    if (haveBest) {
                        bestWm = bestWm * rot * glm::inverse(rotOld);
                    }
                }

                // ---- 旋转解不开时，给叶子关节一点**平移** ----
                //
                // 判据用「旋转实际能移动多远」：`|corr| * |lever|`。它远小于穿透深度时，
                // 说明杠杆臂与推出方向近乎平行——这正是 run f=2.0 的 joint 11：深度
                // 6.6 cm 一直不变，而每步修正只有 0.003 rad、角度才 0.13（远没到 0.6
                // 夹紧）。同一束的根节 joint 9 已经推到 −0.58（贴着夹紧）也救不回来。
                //
                // 只给**链末节**（叶子）：它没有子骨，平移不会沿链放大；代价只是这一片
                // 下摆尖端相对两侧略微错开，形状是"手把布压出一个凹坑"——比手直接穿出
                // 裙面好得多。幅值限 3.5 cm，每步最多 8 mm，600 步结算里是渐进收敛。
                {
                    const float leverLen = glm::length(maxLever);
                    const float movedByRot = glm::length(maxCorr) * leverLen;
                    const bool leaf = (tuning.strandLength <= 1) ||
                                      ((i % std::max(tuning.strandLength, 1)) ==
                                       std::max(tuning.strandLength, 1) - 1);
                    // **默认关**：实测它把 hem 也推坏（walk f=0.4 −0.0361 → −0.0667），
                    // 且加大上限到 25 cm 时穿透只从 6.67 掉到 4.35 cm —— 方向效率仅 23%，
                    // 说明"推最深采样点"并不能代表整片布的位移。留着开关供后续做
                    // 真正的 PBD（每采样点各推一次、按面积加权），别在默认路径上开。
                    static const bool leafOffsetEnabled = [] {
                        const char* e = std::getenv("GLDX_LEAFOFF");
                        return e != nullptr && e[0] == '1';
                    }();
                    if (leafOffsetEnabled && leaf && maxDepth > 0.008f &&
                        movedByRot < 0.35f * maxDepth &&
                        glm::length(maxPushWorld) > 1e-6f) {
                        const glm::vec3 dirW = glm::normalize(maxPushWorld);
                        // 世界 -> **父骨**空间。
                        //
                        // `local[bone][3]` 的平移列是相对**父级**的，所以这里必须用父骨的
                        // 世界旋转来折，而不是本节自己的。用本节基（`maxWm`）时方向
                        // 差一个本节的局部旋转——实测 offset_ 累到 3.5 cm 上限，而穿透
                        // 只从 6.63 cm 掉到 6.34 cm（本该掉 3.5 cm）。
                        glm::mat3 parentRot(1.0f);
                        {
                            const int pj = i - 1;   // 同一束内的父节
                            const int pb = (pj >= 0) ? chain[pj] : -1;
                            if (pb >= 0 && static_cast<std::size_t>(pb) < world.size()) {
                                const glm::mat3 pbasis = glm::mat3(world[static_cast<std::size_t>(pb)]);
                                const float px = glm::length(pbasis[0]);
                                const float py = glm::length(pbasis[1]);
                                const float pz = glm::length(pbasis[2]);
                                if (px > 1e-6f && py > 1e-6f && pz > 1e-6f)
                                    parentRot = glm::mat3(pbasis[0] / px, pbasis[1] / py,
                                                          pbasis[2] / pz);
                            }
                        }
                        {
                            const float step = std::min(maxDepth * 0.6f, 0.012f);
                            offset_[jj] += glm::transpose(parentRot) * (dirW * step);
                            const float olen2 = glm::length(offset_[jj]);
                            if (olen2 > 0.060f) offset_[jj] = offset_[jj] / olen2 * 0.060f;
                            if (std::getenv("GLDX_OFFDBG")) {
                                static int n5 = 0;
                                if (n5++ % 200 == 0)
                                    std::fprintf(stderr,
                                        "[offdbg] joint=%d depth=%.4f lever=%.4f "
                                        "movedByRot=%.5f step=%.5f |off|=%.5f\n",
                                        i, (double)maxDepth, (double)leverLen,
                                        (double)movedByRot, (double)step,
                                        (double)glm::length(offset_[jj]));
                            }
                        }
                    }
                }
            }
        }

        // 写回：局部矩阵右乘本节偏转，再叠上碰撞累积的平移偏置。
        local[static_cast<std::size_t>(bone)] = local[static_cast<std::size_t>(bone)] * rot;
        {
            const std::size_t jw = static_cast<std::size_t>(i);
            if (jw < offset_.size()) {
                const glm::vec3& off = offset_[jw];
                if (glm::length(off) > 1e-7f) {
                    glm::vec4 t = local[static_cast<std::size_t>(bone)][3];
                    t.x += off.x;
                    t.y += off.y;
                    t.z += off.z;
                    local[static_cast<std::size_t>(bone)][3] = t;
                }
            }
        }
    }

    if (advance) {
        prevRootPos_[0] = rootPos;
        prevRootUp_ = rootUp;
    }
}

}  // namespace gldx
