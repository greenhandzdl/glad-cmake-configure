// Cloth probes and the gait signal that drives the skirt.
//
// These sit next to Character because they are pure functions of its rig: given world
// matrices they say where the cloth has to be pushed and which leg is swinging. Both
// the per-frame path and the frozen settle loop call them, which is the reason they are
// a module instead of a block inside the frame loop - the settle loop used to reuse the
// previous frame's probes, and that made the same snapshot irreproducible.
#pragma once

#include <cstddef>
#include <cstdlib>
#include <vector>

#include <glm/glm.hpp>

// NOTE: 这里**不能** `#include` 引擎头。`gldx::Capsule` 属于命名模块 `gldx`，文本
// include 会让它在 global module 里再声明一次，报
// "declaration of 'Capsule' in the global module follows declaration in module gldx"。
// 包含本头的 TU 已经 `import gldx;`，直接用导入的实体即可（同 HANDOFF 里记的坑）。
#include "Character.h"

namespace anim {

struct GaitSwing {
    float left = 0.0f;
    float right = 0.0f;
};

inline GaitSwing ComputeGaitSwing(const Character& character, const std::vector<glm::mat4>& world) {
    GaitSwing out;
    const glm::vec3 fwdRef(0.0f, 0.0f, -1.0f);
    for (int sd = 0; sd < gldx::kRigSides; ++sd) {
        const int bu = character.rig.legUp[sd];
        const int bl = character.rig.legLow[sd];
        if (bu < 0 || bl < 0) continue;
        const glm::vec3 hip(world[(std::size_t)bu][3]);
        const glm::vec3 knee(world[(std::size_t)bl][3]);
        const float sw = glm::dot(knee - hip, fwdRef);
        if (sd == 0) out.left = sw;
        else         out.right = sw;
    }
    return out;
}

/**
 * 布面探针：布料要和**哪些刚体**相撞，以及每个探针的半径。
 *
 * 抽成函数是因为它有两个调用点：每帧的主路径，和冻结时的结算循环。后者原先复用
 * 上一活动帧留下的探针集合——而那一帧的探针取决于"冻结前跑了多少帧"，于是同一个
 * `--freeze-at` 快照的结算结果每次都不一样（指纹实测 19.44 / 19.36 / 19.36）。
 * 结算必须自己按冻结姿态重建，才谈得上可复现。
 */
struct ClothProbes {
    std::vector<glm::vec3> legs;      // 髋/大腿中点/膝/踝，每侧四个
    std::vector<float>     legRadii;
    std::vector<glm::vec3> hands;     // 小臂末端 + 手
    std::vector<glm::vec3> armMids;   // 肩到肘的中点
    float                  legRadius = 0.0f;   // SetLegProbes 的统一半径
};

inline ClothProbes BuildClothProbes(const Character& character,
                             const std::vector<glm::mat4>& world) {
    ClothProbes out;
    const float rad = 0.125f * character.model.unitScale() * 10.0f;   // thigh radius
    out.legRadius = rad;
    for (int sd = 0; sd < gldx::kRigSides; ++sd) {
        const int bu = character.rig.legUp[sd];
        const int bl = character.rig.legLow[sd];
        const int bf = character.rig.foot[sd];
        if (bu >= 0) { out.legs.emplace_back(world[(std::size_t)bu][3]); out.legRadii.push_back(rad); }
        // 大腿中点也要一个探针：腿往前摆时膝盖跑到髋**前面**，小腿仍竖直，于是
        // "髋到膝"的中段正好扫过下摆前片。加点比加半径有效——半径调大会把整圈裙
        // 撑开，中点只补上缺的那一段。
        if (bu >= 0 && bl >= 0) {
            out.legs.emplace_back(glm::mix(glm::vec3(world[(std::size_t)bu][3]),
                                           glm::vec3(world[(std::size_t)bl][3]), 0.55f));
            out.legRadii.push_back(rad * 0.95f);
        }
        if (bl >= 0) { out.legs.emplace_back(world[(std::size_t)bl][3]); out.legRadii.push_back(rad * 0.90f); }
        if (bf >= 0) { out.legs.emplace_back(world[(std::size_t)bf][3]); out.legRadii.push_back(rad * 0.85f); }
        // 手与小臂：下摆在每个站立姿态里都和手同高，不推开就会一直相交。
        //
        // 旧版只有「肘 + 腕」两个探针点，手指完全没有覆盖 —— 一条 15~20 cm 的
        // 手套，能被推住的只有手腕附近那一小块。实测 sit 下 `handToSkirtCloth`
        // 是 −0.0565 m（手插进裙面 5.6 cm），而这两个点的半径只有 4.8 cm。
        // 这里沿「肘 -> 腕」方向再补两个点（腕前 8 / 14 cm），覆盖掌心和指尖。
        for (int b : {character.rig.armLow[sd], character.rig.hand[sd]}) {
            if (b >= 0) out.hands.emplace_back(world[(std::size_t)b][3]);
        }
        if (character.rig.hand[sd] >= 0 && character.rig.armLow[sd] >= 0) {
            const glm::vec3 wrist = world[(std::size_t)character.rig.hand[sd]][3];
            const glm::vec3 elbow = world[(std::size_t)character.rig.armLow[sd]][3];
            const glm::vec3 fwd = wrist - elbow;
            const float flen = glm::length(fwd);
            if (flen > 1e-5f) {
                const glm::vec3 u = fwd / flen;
                out.hands.emplace_back(wrist + u * 0.08f);
                out.hands.emplace_back(wrist + u * 0.14f);
            }
        }
        const int au2 = character.rig.armUp[sd];
        const int al2 = character.rig.armLow[sd];
        if (au2 >= 0 && al2 >= 0) {
            out.armMids.emplace_back(glm::mix(glm::vec3(world[(std::size_t)au2][3]),
                                              glm::vec3(world[(std::size_t)al2][3]), 0.6f));
        }
    }
    return out;
}


/**
 * 身体的**胶囊**碰撞体（世界空间），供 `ChainSolver::SetColliders` 使用。
 *
 * ## 半径为什么是手写的，而不是从网格统计
 *
 * 试过统计：`GLDX_COLLSTAT` 量出的 `大腿 radius90 = 0.91 m` 是假值——这份资产的裙摆顶点
 * 有一部分直接蒙在 `左足D`/`右足D` 上，所以「被大腿骨主导的顶点」里混进了整圈裙摆；
 * 而且按「布料骨骼链」过滤**无效**，那些顶点的主导骨就是腿骨本身。前臂的 0.31 同样被
 * 袖子拉飞。既然网格给不出干净半径，就按仓库的规矩把它当**资产属性**手写，并在
 * `GLDX_COLLSTAT` 里留下测量值作为量级对照（手写值都落在 radius50 与 radius90 之间）。
 *
 * ## 手必须有自己的一段
 *
 * 旧探针对手只有「腕 + 肘」两个点、半径 4.8 cm：手掌本身就接近 9 cm 宽，手指还要再
 * 伸出十来厘米，于是手**几乎从不**推动布面，直接从裙子里穿出去（用户反馈的正是这个）。
 * 这里给手一段 10 cm 的胶囊，方向沿「肘 → 腕」延长（手套的手指就朝那个方向）。
 */
inline std::vector<gldx::Capsule> BuildBodyCapsules(const Character& character,
                                                    const std::vector<glm::mat4>& world) {
    std::vector<gldx::Capsule> out;
    const auto& rig = character.rig;
    auto pos = [&](int b) { return glm::vec3(world[(std::size_t)b][3]); };
    auto add = [&](int a, int b, float r) {
        if (a < 0 || b < 0) return;
        gldx::Capsule c;
        c.a = pos(a);
        c.b = pos(b);
        c.radius = r;
        out.push_back(c);
    };
    // 躯干：髋 -> 脊椎 -> 胸。半径按 MMD 成人比例（身高 2.1 m 时骨盆半宽约 13 cm）。
    add(rig.hips, rig.spine, 0.13f);
    add(rig.spine, rig.chest, 0.12f);
    for (int sd = 0; sd < gldx::kRigSides; ++sd) {
        // 腿：大腿根 -> 膝 -> 踝。
        add(rig.legUp[sd], rig.legLow[sd], 0.085f);
        add(rig.legLow[sd], rig.foot[sd], 0.060f);
        // 臂：肩 -> 肘 -> 腕。
        add(rig.armUp[sd], rig.armLow[sd], 0.048f);
        add(rig.armLow[sd], rig.hand[sd], 0.042f);
        // 手：腕 -> 腕 + 10 cm（沿肘->腕的方向）= 掌 + 指。
        const int bh = rig.hand[sd];
        const int bl = rig.armLow[sd];
        // `GLDX_NOHAND=1`：只关掉**手**的碰撞体，用来验证“手到底有没有推动布”。
        // 与全开对比，差值非零才说明手真的在起作用（否则就是只做了腿）。
        const bool wantHand = std::getenv("GLDX_NOHAND") == nullptr ||
                              std::getenv("GLDX_NOHAND")[0] != '1';
        if (wantHand && bh >= 0 && bl >= 0) {
            const glm::vec3 wrist = pos(bh);
            const glm::vec3 elbow = pos(bl);
            const glm::vec3 fore = wrist - elbow;
            const float flen = glm::length(fore);
            if (flen > 1e-5f) {
                const glm::vec3 fwd = fore / flen;
                // 找一根不平行于前臂的轴，用作手掌横向。
                glm::vec3 side = std::abs(glm::dot(fwd, glm::vec3(0.0f, 1.0f, 0.0f))) < 0.9f
                                     ? glm::vec3(0.0f, 1.0f, 0.0f)
                                     : glm::vec3(1.0f, 0.0f, 0.0f);
                side = glm::normalize(glm::cross(fwd, side));
                // 纵向：腕 -> 指尖（18 cm）。
                gldx::Capsule handLong;
                handLong.a = wrist - fwd * 0.02f;
                handLong.b = wrist + fwd * 0.18f;
                handLong.radius = 0.060f;
                out.push_back(handLong);
                // 横向：掌面（12 cm 宽）。
                gldx::Capsule handSide;
                handSide.a = wrist - side * 0.06f;
                handSide.b = wrist + side * 0.06f;
                handSide.radius = 0.055f;
                out.push_back(handSide);
            }
        }
    }
    return out;
}
}  // namespace anim
