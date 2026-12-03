#ifndef GLDX_ANIM_CLOTHCOLLISION_H
#define GLDX_ANIM_CLOTHCOLLISION_H

/**
 * @file ClothCollision.h
 * @brief 布料碰撞的**纯几何层**：点到胶囊/线段的最近点、推出量。
 *
 * ## 为什么单独一层
 *
 * 碰撞代码最容易错的地方不是「怎么推」，而是「距离算对了没有」——而算错了不会报错，
 * 只会让布面在某个方向上被推错、看起来像「布料自己在抖」。把它拆成无状态、无骨骼、
 * 无 GL 的自由函数，就能用已知答案的小例子逐条验证，而不是在整具角色上猜。
 *
 * ## 与现有「球探针」的区别
 *
 * `ChainSolver` 现在把腿/手当成**球**（球心在关节上、固定半径）。对一段肢体来说球是错的：
 * 大腿是 42 cm 长、半径 6.7 cm 的圆柱，用一个 r=0.125 的球近似，要么把布面在轴向推太远，
 * 要么在径向推不够。胶囊体（线段 + 半径）在同样几个数的前提下正确得多。
 *
 * ## 退化输入
 *
 * 所有函数都必须对退化输入返回**可用**的答案而不是 NaN：
 *   · 线段退化成一点（`a == b`）——本质是球，走 `distance == 0` 分支；
 *   · 采样点**正好落在轴线上**——距离为 0，法向无定义。这里返回一个由调用方给定的
 *     兜底方向，而不是 `normalize(0)`。实测这条坑是真的：NaN 会顺着 palette 传到整具角色，
 *     画面表现是「模型整个炸开」，而 GL 不报任何错。
 */

#include <glm/glm.hpp>

#include <string>

namespace gldx {

/** 一个胶囊碰撞体：线段 `a`--`b` 加半径。世界空间，单位米。 */
struct Capsule {
    glm::vec3 a{0.0f};
    glm::vec3 b{0.0f};
    float     radius = 0.0f;
    /**
     * 布料撞上这个胶囊时，应当朝 `ClothSolver::SetPullCenter()` 给的身体轴**内收**，
     * 而不是沿胶囊径向被推出去。
     *
     * 为什么需要：手臂扫进裙子时，手臂在布**外面**，沿径向推就是"把裙片顶成一块平板"——
     * 画面上是一片硬边外翻，读作穿模失败。真实的布料行为相反：胳膊压过来，布朝大腿内侧
     * 让位。躯干与腿的胶囊仍然用径向推出（那是"挡住"），只有袖子用这一位。
     */
    bool      pullInward = false;
};

/** 一次「布面点被碰撞体挤压」的结果。 */
struct CapsuleHit {
    bool      hit   = false;   // 只有它为 true 时下面三个字段才有意义
    glm::vec3 normal{0.0f};    // 从胶囊表面指向采样点的单位向量（推出的方向）
    float     depth = 0.0f;    // 穿透深度（米），> 0 表示真的进去了
};

/**
 * 线段 `a`--`b` 上离 `p` 最近的点。
 *
 * 退化（`a == b`）时返回 `a`。这个函数单独暴露是因为它要能被单测：胶囊、骨骼、
 * 射线求交都会用到同一份「最近点」语义，各写一遍迟早有一份把 `t` 算成未 clamp 的。
 */
[[nodiscard]] glm::vec3 ClosestPointOnSegment(const glm::vec3& a, const glm::vec3& b,
                                             const glm::vec3& p) noexcept;

/**
 * 布面点 `p` 与胶囊的碰撞检测。
 *
 * @param p            布面采样点的世界位置
 * @param c            胶囊（世界空间）
 * @param surfaceSlack 布面自身的厚度/外缘余量（米）。采样点只是一个点，而一片裙摆的
 *                     外缘比它更远，所以「真的撞上」的门槛是 `radius + surfaceSlack`。
 *                     这块布的真实厚度常用 0.01~0.03；用「采样点到布面外缘的分位数」也行。
 * @param fallback     采样点落在轴线上时的推出方向（世界空间，不必是单位向量；为零向量时
 *                     退回 `(0,0,1)`）。必须是调用方给的确定值——用随机或依赖迭代顺序的
 *                     兜底会破坏 `--freeze-at` 的可复现性。
 */
[[nodiscard]] CapsuleHit ClothVsCapsule(const glm::vec3& p, const Capsule& c,
                                       float surfaceSlack = 0.0f,
                                       const glm::vec3& fallback = glm::vec3(0.0f, 0.0f, 1.0f)) noexcept;

/**
 * 把一次推出量折成绕关节的**角度修正**。
 *
 * 链是角度驱动的（`local[bone] *= rot`），所以位置约束必须回到角度才能施加。
 * 小角近似：`theta = |push| / |lever|`，绕 `cross(lever, push)` 转 `theta` 就能把
 * 采样点朝 `push` 方向移动 `|push|`。
 *
 * @param lever 采样点相对关节的位移（世界空间）。长度过小时返回 0——此时杠杆臂太短，
 *              任何有限的推出都会要求一个无穷大的角度，直接把布面推飞。
 * @param push  期望的位移（世界空间，米）
 * @param maxRadians 单帧限幅。串联链上第 i 节转太多会把第 i+1 节甩出去，
 *              而且下一帧的采样点会跳变，形成抖动。取 0.15~0.25 比较稳。
 * @return 绕**世界**轴的旋转（轴 * 角度），由调用方折进骨骼局部系。
 */
[[nodiscard]] glm::vec3 PushToAngularCorrection(const glm::vec3& lever, const glm::vec3& push,
                                               float maxRadians = 0.2f) noexcept;

/**
 * 让骨轴 `boneDir` 朝 `gravityDir` 对齐所需的旋转（轴 * 角度，世界空间）。
 *
 * 这就是「重力」在角度解算里的正确形式：不是「加一个固定向后倒的角」，而是
 * 「这一节应该垂到重力方向上」。两者的差别在角色**转身**时最明显——固定偏置跟着身体转，
 * 而重力方向在世界里不变。
 *
 * `boneDir` 与 `gravityDir` 应当都已单位化；平行时返回零向量。
 */
[[nodiscard]] glm::vec3 GravityAlignCorrection(const glm::vec3& boneDir,
                                              const glm::vec3& gravityDir) noexcept;

/**
 * 已知答案自检。全过返回空串，否则返回失败项清单（每行一条）。
 *
 * 这些函数的失败模式是「静默算错」——Naive 实现里少一个 clamp、少一个退化分支，
 * 结果是布面被推向奇怪的方向，而没有任何一处会报错。所以判据必须是**已知输入/输出**：
 * 点在线段内/超出两端/线段退化/点在轴线上/完全平行，各一组。
 *
 * 由调用方（demo 的 `GLDX_COLLTEST`）打印；引擎不自己输出 stderr。
 */
[[nodiscard]] std::string ClothCollisionSelfTest();

}  // namespace gldx

#endif  // GLDX_ANIM_CLOTHCOLLISION_H
