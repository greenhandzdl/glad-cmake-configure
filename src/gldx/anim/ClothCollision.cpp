module;

#include "gldx/gmf.hpp"

#include <algorithm>
#include <cmath>

module gldx;

namespace gldx {

namespace {

// 长度小于这个数就当作「退化成一个点」。取 1e-6 m（一微米）是因为骨骼尺度是米级：
// 真实骨骼段长 0.3~0.5 m，退化段只可能来自「父子骨骼重合」这种资产错误。
inline constexpr float kEpsLen = 1e-6f;

}  // namespace

glm::vec3 ClosestPointOnSegment(const glm::vec3& a, const glm::vec3& b,
                                const glm::vec3& p) noexcept {
    const glm::vec3 ab = b - a;
    const float len2 = glm::dot(ab, ab);
    // 退化线段：最近点就是端点本身。不这么写的话下面除 0，t 变 inf/NaN。
    if (!(len2 > kEpsLen * kEpsLen)) return a;
    // clamp 是必须的：不 clamp 时「超出两端」的点会退到延长线上，胶囊于是变成一根
    // 无限长的圆柱，裙子会在角色头顶三米处被推开。
    const float t = std::clamp(glm::dot(p - a, ab) / len2, 0.0f, 1.0f);
    return a + t * ab;
}

CapsuleHit ClothVsCapsule(const glm::vec3& p, const Capsule& c, float surfaceSlack,
                          const glm::vec3& fallback) noexcept {
    CapsuleHit out;
    const float reach = std::max(c.radius + surfaceSlack, 0.0f);
    if (!(reach > 0.0f)) return out;   // 半径 0 = 这个碰撞体不存在，不是「撞上了」

    const glm::vec3 q = ClosestPointOnSegment(c.a, c.b, p);
    const glm::vec3 d = p - q;
    const float dist = glm::length(d);

    // 严格小于：正好贴在表面上不算穿透，否则每帧都会产生一个 0 深度的修正，
    // 在 2~3 次迭代里来回加，布面会在接触点附近自己抖。
    if (!(dist < reach)) return out;

    out.hit = true;
    out.depth = reach - dist;
    if (dist > kEpsLen) {
        out.normal = d / dist;
    } else {
        // 采样点正好落在轴线上：法向在这个位置**没有定义**，随便取一个都行，但必须是
        // 确定的。`normalize(0)` 会给 NaN，而 NaN 顺着 palette 传到整具角色，画面
        // 表现是「模型炸开」且 GL 不报错——这条在仓库里已经踩过一次。
        const glm::vec3 fb = (glm::length(fallback) > kEpsLen) ? fallback : glm::vec3(0.0f, 0.0f, 1.0f);
        out.normal = glm::normalize(fb);
    }
    return out;
}

glm::vec3 PushToAngularCorrection(const glm::vec3& lever, const glm::vec3& push,
                                  float maxRadians) noexcept {
    const float leverLen = glm::length(lever);
    const float pushLen = glm::length(push);
    if (!(leverLen > 1e-4f) || !(pushLen > 1e-6f)) return glm::vec3(0.0f);

    const glm::vec3 axis = glm::cross(lever, push);
    const float axisLen = glm::length(axis);
    // lever 与 push 平行：把点沿杠杆臂方向推是**转不出来的**（需要平移）。返回零，
    // 让调用方知道这次约束只能靠平移解决——静默给一个任意轴会让布面绕轴乱转。
    if (!(axisLen > 1e-6f)) return glm::vec3(0.0f);

    // 小角近似：弧长 = 半径 * 角度。|push| 里平行于 lever 的分量转不出来，用叉积长度
    // 反推有效位移，比直接拿 |push| 更稳（垂直时两者相等）。
    const float effective = std::min(pushLen, axisLen / std::max(leverLen, 1e-4f) * leverLen);
    const float theta = effective / leverLen;
    const float clamped = std::clamp(theta, -std::abs(maxRadians), std::abs(maxRadians));
    return glm::normalize(axis) * clamped;
}

glm::vec3 GravityAlignCorrection(const glm::vec3& boneDir, const glm::vec3& gravityDir) noexcept {
    const glm::vec3 axis = glm::cross(boneDir, gravityDir);
    const float axisLen = glm::length(axis);
    const float dotv = std::clamp(glm::dot(boneDir, gravityDir), -1.0f, 1.0f);
    // 已经平行（同向或反向）：不需要转。反向时叉积为零而角度是 pi，绕哪根轴都行——
    // 这种情况由调用方按「链的静止朝向」处理，不在这里猜。
    if (!(axisLen > 1e-6f)) return glm::vec3(0.0f);
    const float angle = std::acos(dotv);
    return glm::normalize(axis) * angle;
}

std::string ClothCollisionSelfTest() {
    std::string fail;
    auto near = [](glm::vec3 v, glm::vec3 want) { return glm::length(v - want) < 1e-5f; };
    auto addF = [&](const char* what, bool ok) { if (!ok) fail += what, fail += "\n"; };

    // ---- ClosestPointOnSegment：夹在段内 / 超出两端 / 退化 ----
    const glm::vec3 a(0.0f, 0.0f, 0.0f), b(1.0f, 0.0f, 0.0f);
    addF("closest: inside",   near(ClosestPointOnSegment(a, b, glm::vec3(0.5f, 1.0f, 0.0f)), glm::vec3(0.5f, 0.0f, 0.0f)));
    addF("closest: before-a", near(ClosestPointOnSegment(a, b, glm::vec3(-1.0f, 0.0f, 0.0f)), a));
    addF("closest: after-b",  near(ClosestPointOnSegment(a, b, glm::vec3(2.0f, 0.0f, 0.0f)), b));
    addF("closest: degenerate", near(ClosestPointOnSegment(a, a, glm::vec3(1.0f, 1.0f, 0.0f)), a));

    // ---- ClothVsCapsule：竖直胶囊，半径 0.1 ----
    Capsule c; c.a = glm::vec3(0.0f); c.b = glm::vec3(0.0f, 1.0f, 0.0f); c.radius = 0.1f;
    {
        const CapsuleHit h = ClothVsCapsule(glm::vec3(0.0f, 0.5f, 0.05f), c);
        addF("capsule: penetrating -> hit", h.hit);
        addF("capsule: depth", near(glm::vec3(h.depth), glm::vec3(0.05f)));
        addF("capsule: normal", near(h.normal, glm::vec3(0.0f, 0.0f, 1.0f)));
    }
    addF("capsule: outside -> miss", !ClothVsCapsule(glm::vec3(0.0f, 0.5f, 0.2f), c).hit);
    addF("capsule: exactly on surface -> miss",
         !ClothVsCapsule(glm::vec3(0.0f, 0.5f, 0.1f), c).hit);
    {
        // 采样点落在轴线上：法向无定义，必须退回调用方给的兜底方向而不是 NaN
        const CapsuleHit h = ClothVsCapsule(glm::vec3(0.0f, 0.5f, 0.0f), c, 0.0f, glm::vec3(1.0f, 0.0f, 0.0f));
        addF("capsule: on-axis -> hit", h.hit);
        addF("capsule: on-axis normal is finite", std::isfinite(h.normal.x) && std::isfinite(h.normal.y) && std::isfinite(h.normal.z));
        addF("capsule: on-axis uses fallback", near(h.normal, glm::vec3(1.0f, 0.0f, 0.0f)));
    }
    {
        // 超出端点的球帽：点在上方 0.05 处、离顶端 0.05 -> 深度 0.05
        const CapsuleHit h = ClothVsCapsule(glm::vec3(0.0f, 1.05f, 0.0f), c);
        addF("capsule: cap end -> hit", h.hit);
        addF("capsule: cap end normal", near(h.normal, glm::vec3(0.0f, 1.0f, 0.0f)));
    }
    {
        Capsule z; z.a = z.b = glm::vec3(0.0f); z.radius = 0.1f;
        const CapsuleHit h = ClothVsCapsule(glm::vec3(0.0f, 0.05f, 0.0f), z);
        addF("capsule: degenerate behaves as sphere", h.hit && std::isfinite(h.depth));
    }
    {
        Capsule none; none.radius = 0.0f;
        addF("capsule: zero radius never hits", !ClothVsCapsule(glm::vec3(0.0f), none).hit);
    }

    // ---- PushToAngularCorrection ----
    {
        const glm::vec3 corr = PushToAngularCorrection(glm::vec3(0.0f, 0.0f, 1.0f), glm::vec3(1.0f, 0.0f, 0.0f), 1.0f);
        // 杠杆臂 +Z，推 +X -> 绕 +Y 转 1 rad（限幅放到 1.0 以便验证角度本身）
        addF("angular: axis is +Y", near(glm::normalize(corr), glm::vec3(0.0f, 1.0f, 0.0f)));
        addF("angular: angle = |push|/|lever|", std::fabs(glm::length(corr) - 1.0f) < 1e-4f);
    }
    {
        const glm::vec3 corr = PushToAngularCorrection(glm::vec3(0.0f, 0.0f, 1.0f), glm::vec3(1.0f, 0.0f, 0.0f), 0.2f);
        addF("angular: clamp respected", glm::length(corr) <= 0.2f + 1e-5f);
    }
    addF("angular: parallel -> zero",
         near(PushToAngularCorrection(glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(2.0f, 0.0f, 0.0f)), glm::vec3(0.0f)));
    addF("angular: zero lever -> zero",
         near(PushToAngularCorrection(glm::vec3(0.0f), glm::vec3(1.0f, 0.0f, 0.0f)), glm::vec3(0.0f)));

    // ---- GravityAlignCorrection ----
    {
        const glm::vec3 corr = GravityAlignCorrection(glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f));
        addF("gravity: 90 deg -> half pi", std::fabs(glm::length(corr) - 1.5707964f) < 1e-4f);
        addF("gravity: axis is -Z", near(glm::normalize(corr), glm::vec3(0.0f, 0.0f, -1.0f)));
    }
    addF("gravity: already aligned -> zero",
         near(GravityAlignCorrection(glm::vec3(0.0f, -1.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f)), glm::vec3(0.0f)));

    return fail;
}

}  // namespace gldx
