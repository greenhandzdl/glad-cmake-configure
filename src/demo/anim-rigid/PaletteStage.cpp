// Implementation of the skinning + grounding stage. See PaletteStage.h.
//
// Include order is the repo's module rule: standard headers, then `import`, then the
// demo headers that name gldx types.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <vector>

import gldx;

#include "PaletteStage.h"
#include "ClothProbes.h"

namespace anim {

void BuildGroundPalette(Character& character, View& view, const gldx::RiggedModel& model,
                        float clipSeconds) {
    // ---- lower the whole body for poses that fold the legs ----
    //
    // Rotating the knees cannot lower the pelvis: the pose sources write joint
    // angles, and on MMD rigs the legs (`下半身`) and the torso (`上半身`) are
    // SIBLINGS under `腰`. So a crouch came out as "standing with bent knees"
    // (head 1.689 m vs idle 1.702 m) and a sit stayed at standing height.
    //
    // Translating the common ancestor is the one place that moves both halves.
    // The amount comes from the geometry: how much shorter the hip-to-ankle
    // distance is once the legs fold.
    if (character.bodyRoot >= 0) {
        float drop = 0.0f;
        if (view.requestAction == Action::Crouch ||
            view.requestAction == Action::CrouchWalk) {
            const float hipA = character.tune.crouchHip;
            const float kneeA = character.tune.crouchKnee;
            // Thigh / shin shares of the leg; shin sees the SUM of both angles
            // because it inherits the hip rotation.
            constexpr float kThigh = 0.48f, kShin = 0.52f;
            const float folded = kThigh * std::cos(hipA) +
                                 kShin * std::cos(hipA - kneeA);
            drop = std::max(1.0f - folded, 0.0f) * model.legLengthMetres();
        } else if (view.requestAction == Action::Sit) {
            drop = -character.sitRise;   // authored seated height, already tuned
        }
        if (drop > 1e-4f) {
            gldx::TranslateBone(character.pose, model.restWorld(), character.bodyRoot,
                                -character.rig.up * drop);
        }
    }

    model.skeleton().ComputeSkinning(character.pose, model.Mat4(), character.palette);

    // ---- 让布面服从手和手臂，而不是让肢体躲开裙子 ----
    //
    // 历史：上一轮为了让手离开裙锥，给 walk/run/jump 加了 0.75 rad 的“绕 up 外展”。
    // 数值上确实把手-裙间隙推成正值，但它把整条垂着的手臂扫向身体**前方**——walk
    // 读起来像“伸手去够东西”，与线上版本的自然垂臂步态明显不同（用户要求动作不变）。
    //
    // 所以这里反方向做：**手臂姿态与 pose 完全不改**，只在调色板层让裙片让位。
    // 判据沿用 `GLDX_PEN` 的那一条：胶囊表面到裙面采样点的间隙为负时，把该裙骨推开。
    // 胶囊取手（长 0.060 / 掌面 0.055）与整条手臂（上臂 0.048 / 前臂 0.042）——
    // 用户说的“手的穿模包括手臂”就是前臂从袖口往下钻进裙面那一段。
    //
    // 推的方向取 `p - q`（从胶囊轴指向布面点），不是水平径向：手在裙锥内时两者
    // 同向；但手臂垂在裙锥**外**侧时，径向推会把布推向手臂、越推越穿（迭代会发散）。
    // `p - q` 保证每次把布推到它所在的那一侧之外。
    //
    // 两种错误写法都踩过，别重走：
    //   ① 改 `character.pose` 再蒙皮、不还原：pose 是跨帧状态，下一帧布料解算读到
    //      被推过的裙骨，一推一拉来回震荡，两次同参数运行差出 218 万字节；
    //   ② 在蒙皮前推 palette：palette 这时还是上一帧的，推错了输入。
    // 现在顺序是 蒙皮 → 推 palette → 贴地，palette 只在这一帧被消费，无跨帧状态。
    //
    // 迭代 3 轮：每轮从更新过的 palette 重新量世界矩阵，按剩余深度继续推；
    // 一轮推不完（布面与胶囊是斜交，位移不完全沿法线），三轮后残差 < 1 mm。
    //
    // 世界矩阵由 palette 反推：`palette[i] = model · world_rig · restWorld⁻¹`，
    // 所以 `palette[i] * restWorld[i]` 就是模型空间的骨骼世界矩阵（与顶点着色器同口径）。
    if (character.rig.hips >= 0 &&
        !character.chainSurface[static_cast<int>(gldx::RigChainKind::Skirt)].empty() &&
        character.palette.size() == model.restWorld().size()) {
        const auto& sk = character.rig.chains[static_cast<int>(gldx::RigChainKind::Skirt)];
        const auto& samples = character.chainSurface[static_cast<int>(gldx::RigChainKind::Skirt)];
        std::vector<glm::mat4> world(character.palette.size());
        for (int iter = 0; iter < 3; ++iter) {
            for (std::size_t i = 0; i < world.size(); ++i)
                world[i] = character.palette[i] * model.restWorld()[i];
            const std::vector<gldx::Capsule> caps = BuildBodyCapsules(character, world);
            // 有效半径：手胶囊就是手套半径；前臂额外加“袖片余量”。
            //
            // 这份资产的袖子是 MMD 的平片袖（白底蓝条），蒙在前臂骨上、比皮肤宽
            // 7 cm 左右。用 0.042 的皮肤半径去推，布面停在袖筒里，侧视仍能看到
            // 袖子从裙面穿出来（walk yaw=90°）。上臂的袖片不在这里，不加余量。
            std::vector<std::pair<int, float>> limbCaps;
            for (std::size_t ci = 0; ci < caps.size(); ++ci) {
                const float r = caps[ci].radius;
                if (std::abs(r - 0.060f) < 1e-4f || std::abs(r - 0.055f) < 1e-4f)
                    limbCaps.emplace_back(static_cast<int>(ci), r);
                else if (std::abs(r - 0.048f) < 1e-4f)
                    limbCaps.emplace_back(static_cast<int>(ci), r);
                else if (std::abs(r - 0.042f) < 1e-4f)
                    limbCaps.emplace_back(static_cast<int>(ci), r + 0.07f);
            }
            if (limbCaps.empty()) break;
            // 每根裙骨的最深插入：深度 + 该点的推出方向（世界系，单位向量）。
            std::vector<float> depth(world.size(), 0.0f);
            std::vector<glm::vec3> dir(world.size(), glm::vec3(0.0f));
            for (const gldx::SurfaceSample& s : samples) {
                if (s.joint < 0 || s.joint >= sk.count) continue;
                const int b = sk.bones[s.joint];
                if (b < 0 || static_cast<std::size_t>(b) >= world.size()) continue;
                const glm::vec3 p(world[static_cast<std::size_t>(b)] *
                                  glm::vec4(s.offset, 1.0f));
                for (const auto& [ci, effR] : limbCaps) {
                    const gldx::Capsule& c = caps[static_cast<std::size_t>(ci)];
                    const glm::vec3 q = gldx::ClosestPointOnSegment(c.a, c.b, p);
                    const glm::vec3 away = p - q;
                    const float dist = glm::length(away);
                    const float gap = dist - effR - s.radius;
                    if (gap < 0.0f && dist > 1e-5f) {
                        const std::size_t bi = static_cast<std::size_t>(b);
                        if (-gap > depth[bi]) {
                            depth[bi] = -gap;
                            dir[bi] = away / dist;
                        }
                    }
                }
            }
            constexpr float kMaxPush = 0.05f;   // 单轮单骨上限，避免把布弹飞
            bool pushedAny = false;
            for (int i = 0; i < sk.count; ++i) {
                const int b = sk.bones[i];
                if (b < 0 || static_cast<std::size_t>(b) >= world.size()) continue;
                const std::size_t bi = static_cast<std::size_t>(b);
                const float d = depth[bi];
                if (d <= 1e-4f || d > 0.15f) continue;   // 量级异常（结算中途）不推
                glm::mat4& m = character.palette[bi];
                const glm::vec3 push = dir[bi] * std::min(d, kMaxPush);
                m[3][0] += push.x;
                m[3][1] += push.y;
                m[3][2] += push.z;
                pushedAny = true;
            }
            if (!pushedAny) break;
        }
    }
    // Ground contact, solved forward from the pose instead of authored by
    // hand: find the lowest of the four sole points *after* posing, then
    // slide the whole character down/up by that amount. The pelvis bob
    // then falls out of the gait (two dips per cycle, deepest at double
    // support) and it cannot drift out of sync with the legs - which is
    // exactly the failure mode of the first version, where the legs
    // scissored and the feet stayed flat on the floor.
    //
    // The solve is NOT the whole vertical story: a jump asks for its own arc
    // on top of it (`VerticalShiftFor`, which owns the grounded/airborne
    // split). Gating the solve off for the flight and stopping there - which
    // is what this demo used to do - leaves the character hanging at standing
    // height with its legs tucked, because nothing supplies the rise.
    const gldx::GroundContact::Solution solved =
        character.ground.Solve(character.palette);
    const float solvedLift = solved.valid() ? solved.lift : 0.0f;
    // `clipSeconds`, NOT `animSeconds`. The arc functions take a CLIP time; the
    // absolute clock is only equal to it when the action started at t = 0. With
    // `animSeconds` here, pressing 6 three seconds into a session asked the jump
    // arc "how high are you at t = 3 s of a 1.03 s clip", got 0 (clamped past the
    // end), and the character stayed glued to the floor - the whole reason the
    // live jump never left the ground while `--on trace` (which starts at t = 0)
    // showed the arc rising correctly.
    const float shift = VerticalShiftFor(character, view.requestAction, clipSeconds,
                                         solvedLift);
    view.groundLift = shift;
    view.airRise = (view.requestAction == Action::Jump && character.jumpSource)
                       ? character.jumpSource->AirborneRiseAt(clipSeconds)
                       : 0.0f;
    if (solved.valid() && view.walk) {
        gldx::GroundContact::ApplyLift(character.palette, shift);

    // ---- 用"即将上传的调色板"把角色贴到地面 ----
    //
    // 在此之前所有高度修正都读的是另一个时刻的 palette，于是报告说 `sole
    // 0.000` 而画面悬空。这里改成：算完 palette、在它被上传之前，直接量它的
    // 最低顶点，再把它整体下移。量什么就改什么，中间没有第二个数据源。
    //
    // 只对"应该踩在地上"的动作生效：jump 的腾空高度是作者给的，run 有腾空
    // 段，把它们拉下来会把跳跃删掉。
    if (view.walk && !character.probeVerts.empty()) {
        float low = 1.0e9f;
        for (const gldx::SkinnedVertex& v : character.probeVerts) {
            glm::vec4 q(0.0f);
            for (int i = 0; i < 4; ++i) {
                if (v.boneWeight[i] <= 0.0f) continue;
                const std::size_t bi = v.boneIndex[i];
                if (bi < character.palette.size())
                    q += v.boneWeight[i] *
                         (character.palette[bi] * glm::vec4(v.position, 1.0f));
            }
            low = std::min(low, q.y);
        }
        // Run is NOT in this list any more. It used to be, which meant it got
        // no vertical correction at all and hovered 0.135 m up for the whole
        // cycle. It is handled by a constant offset below instead: per-frame
        // grounding would flatten its flight phase, and "no correction" is the
        // hover. The offset is the cycle minimum, so the lowest instant of the
        // cycle is what plants on the floor.
        const bool airborne = (view.requestAction == Action::Jump) ||
                              (view.requestAction == Action::Swim);
        if (view.requestAction == Action::Run && character.runGroundReady) {
            gldx::GroundContact::ApplyLift(character.palette,
                                           character.runGroundOffset);
        }
        // Which vertices may define "the floor" for this pose.
        //
        // For a seated pose it must be the SEAT, not "whatever hangs lowest".
        // Measured: the lowest vertex was `右リボン大２` - a ribbon dangling from
        // the costume - so the grounding pass planted the RIBBON on the floor and
        // left the hips ~20 cm up. A ribbon is not what a person sits on.
        const bool seated = (view.requestAction == Action::Sit);
        // Iterate: skinning is not a rigid translation, so moving every bone
        // by -d does not move the lowest vertex by exactly -d when that vertex
        // is blended across bones. One pass measured crouch still 20 cm high.
        // A seated pose folds the thighs up through the skirt, so the hem has to
        // move out of the way. Lifting the skirt CHAIN bones (not the skirt mesh)
        // is the one lever that works without re-authoring the costume: the
        // palette is already built here, and translating a chain bone drags its
        // panels - and the ribbons hanging off them - up with it.
        //
        // Amount is measured against the poke-through, not guessed: see the
        // `--action sit` front view.
        // 步态时下摆略微"骑上去"。
        //
        // 短裙 + 摆腿：大腿一旦摆过下摆边缘，布面再怎么被推开也挡不住那条腿
        // 切过下摆线——真实的短裙是靠下摆**沿腿滑上去**的。给一个很小的抬升
        // 与外扩，让下摆贴着大腿走，而不是停在原地被切开。
        if (!seated &&
            (view.requestAction == Action::Walk ||
             view.requestAction == Action::Run ||
             view.requestAction == Action::CrouchWalk)) {
            float gaitLift = 0.020f;
            if (const char* ov = std::getenv("GLDX_GAITLIFT"))
                gaitLift = static_cast<float>(std::atof(ov));
            const int ks = static_cast<int>(gldx::RigChainKind::Skirt);
            const int kc = character.rig.chains[ks].count;
            const glm::vec3 hipP(character.palette[(std::size_t)character.rig.hips][3]);
            for (int i = 0; i < kc; ++i) {
                const int b = character.rig.chains[ks].bones[i];
                if (b < 0 || static_cast<std::size_t>(b) >= character.palette.size())
                    continue;
                glm::mat4& m = character.palette[static_cast<std::size_t>(b)];
                m[3][1] += gaitLift;
                glm::vec3 rad(m[3][0] - hipP.x, 0.0f, m[3][2] - hipP.z);
                const float len = glm::length(rad);
                if (len > 1.0e-4f) {
                    rad /= len;
                    m[3][0] += rad.x * 0.012f;
                    m[3][2] += rad.z * 0.012f;
                }
            }
        }
        if (seated) {
            float skirtLift = 0.045f;
            if (const char* ov = std::getenv("GLDX_SKIRTLIFT"))
                skirtLift = static_cast<float>(std::atof(ov));
            float skirtFlare = 0.200f;
            if (const char* ov = std::getenv("GLDX_SKIRTFLARE"))
                skirtFlare = static_cast<float>(std::atof(ov));
            const int ks = static_cast<int>(gldx::RigChainKind::Skirt);
            const int kc = character.rig.chains[ks].count;
            const glm::vec3 hipP(character.palette[(std::size_t)character.rig.hips][3]);
            for (int i = 0; i < kc; ++i) {
                const int b = character.rig.chains[ks].bones[i];
                if (b < 0 || static_cast<std::size_t>(b) >= character.palette.size())
                    continue;
                glm::mat4& m = character.palette[static_cast<std::size_t>(b)];
                m[3][1] += skirtLift;
                // Push the panel OUTWARD along the radial (horizontal) direction,
                // so the hem drapes around the folded thighs instead of the knees
                // pushing through it. Lifting alone only trades clipping for a
                // skirt that looks hoisted off the waist.
                glm::vec3 rad(m[3][0] - hipP.x, 0.0f, m[3][2] - hipP.z);
                const float len = glm::length(rad);
                if (len > 1.0e-4f) {
                    rad /= len;
                    m[3][0] += rad.x * skirtFlare;
                    m[3][2] += rad.z * skirtFlare;
                }
            }
        }
        // For a seated pose the support is BODY SKIN: the buttocks, the backs of
        // the thighs and the shins. It is NOT:
        //   - the hair/tail/skirt chains (they hang below and would be planted on
        //     the floor instead - measured: the lowest vertex was the ribbon bone
        //     `右リボン大２`, which left the hips hovering ~20 cm up), nor
        //   - a hand-picked bone list containing only `hips` (its vertices sit
        //     inside the pelvis, far above the skin that actually touches).
        //
        // So: everything EXCEPT the secondary-motion chains.
        std::vector<int> chainBones;
        if (seated) {
            for (int k = 0; k < gldx::RigChainKindCount; ++k) {
                const auto& ch = character.rig.chains[k];
                for (int t = 0; t < ch.count; ++t) chainBones.push_back(ch.bones[t]);
            }
        }
        for (int pass = 0; !airborne && pass < 4; ++pass) {
            float now = 1.0e9f;
            for (const gldx::SkinnedVertex& v : character.probeVerts) {
                if (seated) {
                    // Skip vertices whose DOMINANT bone belongs to a chain.
                    int dom = -1;
                    float bestW = 0.0f;
                    for (int i = 0; i < 4; ++i) {
                        if (v.boneWeight[i] > bestW) {
                            bestW = v.boneWeight[i];
                            dom = static_cast<int>(v.boneIndex[i]);
                        }
                    }
                    if (dom >= 0 &&
                        std::find(chainBones.begin(), chainBones.end(), dom) !=
                            chainBones.end())
                        continue;
                }
                glm::vec4 q(0.0f);
                for (int i = 0; i < 4; ++i) {
                    if (v.boneWeight[i] <= 0.0f) continue;
                    const std::size_t bi = v.boneIndex[i];
                    if (bi < character.palette.size())
                        q += v.boneWeight[i] *
                             (character.palette[bi] * glm::vec4(v.position, 1.0f));
                }
                now = std::min(now, q.y);
            }
            if (!std::isfinite(now) || std::abs(now) < 1e-4f) break;
            gldx::GroundContact::ApplyLift(character.palette, -now);
        }
        (void)low;
    }
    }
    // Where the lowest sole ended up after the shift: the number that says
    // "planted" (0) or "in the air" (>0). Printed in millimetres because
    // "0.000 m" in a panel is indistinguishable from "not measured".
    view.soleHeight = solved.valid() ? (-solved.lift + shift) : 0.0f;
}

}  // namespace anim
