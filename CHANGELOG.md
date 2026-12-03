# 更新日志 / Changelog

本文件记录 `GLFW_Template`（`gldx` 引擎（旧名 `gfx`）+ 演示应用）各版本的变更。历史条目保留当时的 `gfx` 旧称不改写；Unreleased 顶部起用 `gldx`。
版本标签遵循 [语义化版本](https://semver.org/lang/zh-CN/)。

## Unreleased

（暂无）

## v1.9.0

本版把 `anim-rigid` 的**手/手臂穿裙**从"调参数"推进到"修几何"：根因是手臂碰撞体一直是错的（双重缩放 → 半径 4 mm、离手骨数米），
于是此前所有取证都显示 `sleeve contacts=0`。修好代理几何后，把避让放到**渲染顶点**上做，八动作 × 两相位的手部穿透全部归零；
同时把默认裙摆退回逐片骨骼链，去掉粒子解算带来的合成碎皱。另修了三处让布料帧时从 657 ms 起跳的派生状态缺陷。

### 修复 `anim-rigid`：手不再被裙布穿过（根因是碰撞体几何，不是响应方向）

- **手臂碰撞体几何错误**：`FitSleeveProxy` 已把顶点乘 `unitScale` 换算成米，`PosedSleeveProxies` 又用
  `world[bone] * inverse(restWorld[bone])`（期待**骨骼空间**坐标）去变换 → **双重缩放**。实测胶囊半径 **4 mm**、两端相距 1 mm、
  位置离手骨数米，所以 `sleeve contacts` 恒为 0，"调碰撞方向"无从谈起。
  改法：加载期存 256 个手套/前臂顶点/部位，**每帧用 `palette` 蒙皮后拟合胶囊**（修正后半径 3.6–4.7 cm、端点落在手骨旁）。
- **渲染顶点级碰撞投影**：对每个渲染顶点做收敛式投影（最多 8 轮，直到最深穿透 < 0.1 mm），先躯干/腿、后手臂；
  手臂用**最小位移**（沿径向推到胶囊表面，位移 = 穿透深度）而不是"朝髋轴推"——后者虽也归零，但 `max shift` 达 **127 mm**，
  等于把个别顶点甩出十几厘米、在裙面鼓出一个尖。几何无解时（`jump` 手夹在腿与裙之间）按优先级**保手臂**。
- **`Character::ClothMeshState::renderNeighbors`**：按位置焊接（0.2 mm）后建邻接，MMD 的三角形汤才有可用表面；用于位移低通与表面粗糙度量测。
- **实测（8 动作 × 2 相位，冻结帧）**：手臂内渲染顶点 930/1466/2906/2102/1137/695/292/36 → **全部 0**；
  最深穿透 51.4 mm → **0.0 mm**；**max shift = 穿透深度**（12–55 mm，最小可行修正）；表面邻域粗糙度 5.28–6.96 mm（基线 5.27–5.30 mm）。

### 变更 `anim-rigid`：默认裙摆回到逐片骨骼链，粒子解算降为显式对照

- 粒子解算的**形状目标**把布拽向站立锥面，与蹲/坐/游泳的折叠姿态对抗，产出的就是用户看到的"又皱又脏"。
  默认改走**逐片骨骼链**（保留资产自带折边，不再叠加程序化二次变形）；粒子解算保留为 `GLDX_PARTICLE_SKIRT=1` 显式开关。
- 新增 `GLDX_HANDPEN=1`：逐帧打印 `contacts（修正前/后）、worst、max shift、mean shift、surface`，
  让"手有没有被布穿过"从看图变成读数。

### 性能与确定性（`gldx/anim/ClothSolver`）

- **`RebuildBroadphase()` 从不重建派生状态**：只 push 到 `selfPairs_`，而唯一的清理点 `ClearContacts()` 只在 `Initialize`/`Reset` 里调，
  导致配对表无界增长、`ProjectSelfCollisions` 每帧遍历 60 遍（冻结路径 `Settle(600)` 单帧触发 300 次重建）——
  这是**冻结快照长期只有 1 fps** 的原因。改为每次重建都清 `broadphase_` 与 `selfPairs_` 并去重。
- **`ProjectCapsules` 的 `FallbackNormal` 被当作实参提前求值**：它只在"采样点落在胶囊轴线上"才会用到，却对每个（粒子×胶囊）对每轮都算，
  `sample` 实测占整帧 98/745。改为惰性求值 + 胶囊 AABB 剔除。
- **`ProjectDistances` 在 6,057 次循环里算 `std::pow`**：软度只依赖约束种类（三个值），每帧却算 363k 次；提到循环外（保持除法，逐位不变）。
- **冻结期 `Settle(600)` 每帧重跑**：时钟冻结时输入恒定，改为"冻结瞬时"结算一次，时钟恢复流动时复位；首帧结果与旧代码逐位相同。

### 验收

- `GLDX_COLLTEST=1` 通过；八动作冻结 A/A 单发两次**全部 0 字节**；整帧中位 **7.9–9.7 ms**（优化前 657 ms ≈ 1.5 fps）。
- 文档：`doc/developer/cloth-collision.md` 新增 §16.1–16.2g（性能账、重建、碰撞方向、层间穿插、按夹层聚类、手臂碰撞体根因、投影代价与形态）。

## v1.7.3

本版给 `anim-rigid` 这条线收尾：交接文档 `HANDOFF-anim-rigid.md` 里列的三个缺陷全部定位到**根因**（不是靠调参）并复测，
另外接上 `AI_MATKEY_TWOSIDED` 这条加载器一直在解析、却从没人读过一面的资产信号。版本号只进一位，不引入新的引擎子系统。

### 修复 `anim-rigid`：冻结快照可复现、裙摆不再撕开、`crouch` 等于 `crouchwalk`

- **冻结快照不可复现（同一个二进制、同样 argv，两次跑出不同像素）**：根因不在弹簧、呼吸时钟或探针复用，而在**结算的门判错了**——
  `if (view.freezeAt > 0.0f)` 是"命令行要求冻结"，不是"时钟已经停住"，**第一帧就满足它**；而 `FrameInfo::time` 在 `onFrame` **之前**就采好了
  （`App::Run` 里 `now = glfwGetTime()` 在回调前），模型加载那次几秒的阻塞不在里面，于是第一帧拿到的是"窗口/上下文/字体初始化花了多久"
  （实测 0.19~0.26 s，每次不同）。结果是结算被喂进 t≈0.2 s 的姿态、快照却在 t=1.0 s 的姿态上画。改判 `view.clock >= freezeAt`
  （它本来就是 `min(info.time, freezeAt)`，只有越过之后才恒等于 freezeAt）。另修两处同源的错：结算循环每一步都要从**冻结姿态**重新施加角度
  （`Solve` 的写回是 `local[bone] *= rot`，600 步连着叠会把世界矩阵转过 600 次，而循环里的探针、摆腿信号、`tuck` 的侧向符号全在读那个世界），
  以及结算结束后把 pose 还原（紧接着的常规二次运动还会用 dt=0 再施加一次角度——dt=0 只跳过积分、不跳过写回）。
  **取证**：九种动作（idle/walk/run/crouch/crouchwalk/attack/jump/sit/swim）× 两次运行，BMP `cmp` **差 0 字节**（此前 46 万字节、
  `[settlehash]` 5.108 / 4.884 / 4.913）。
- **走路时裙摆那道撕开的三角翻片**：上一版把它归给蒙皮权重，**不是**——`GLDX_NO_SECONDARY=1`（整条二次运动关掉）时同一帧的裙摆是完整锥面。
  根因在 `ChainSolver`：每片裙片的"朝外"方向量的是 `bonePos - chain[0]`，而 `chain[0]` 只是**第 1 片裙片的根**，不是身体轴
  （实测各片根部相对它的侧向偏移 -0.071~+0.198 m），于是对面那几片的指向**穿过身体**、`sideSign` 被分到错的一侧，相邻两片拿到方向相反的摆腿信号；
  而且 `side`/`fwd` 是从 `(0,0,1)` 推的，隐含假设"身体正对世界 -Z"（转身时 `fwd` 只取到 ±0.85），左右还是**硬切**。
  改法：中线取各片**根关节的水平重心**，侧向/前向取**链根骨的世界轴列**，左右按侧向分量线性混合。相邻两片的摆腿角差从 0.27 rad 降到 0.15 rad，
  画面上翻片消失、裙摆回到锥面。`tuck` 的侧向符号也改用同一个中线（原来同样分错边）。
- **`crouch` 不等于 `crouchwalk@phase 0`**：`--on report` 那行断言一直在打印失败值 0.236，只是没人看。根因是 `Setup.cpp` 里
  `crouchSource` 用 `character.tune`（**站立**步态）构造，而 `crouchWalkSource` 用的是收窄过的 `crouchTune`（`hipSwing*0.54` 等）——
  两个源用的根本不是同一条曲线。改为共用 `crouchTune`，现在是 `t=0 pose 0.000000e+00, drawn palette 0.000000e+00`
  （`worst over a breath 3.000e-02` 是刻意保留的呼吸幅度）。
- **接上 `AI_MATKEY_TWOSIDED`**：加载器一直在解析 `SkinnedMaterial::twoSided`，却没有任何消费者。新增
  `RiggedModel::isTwoSided()` 与 demo 的 `--on twoside`（逐材质、默认关）。实测这份 PMX **一个材质都没标双面**，
  所以它对这具资产是空开关（与默认**逐字节相同**）——但它是唯一能表达"这块面是单面薄片"的资产信号，换一份老实标了它的资产就直接可用。
  顺带把下摆花边那道锯齿缺口的证据链定死：关剔除能补缺口但把整圈裙子的**未受光内壁**露出来（读数更差），所以默认保持现状。
- **探针搬出帧循环**：六个纯诊断探针（`GLDX_PEN` / `GLDX_SKIRTTRACE` / `GLDX_SKIRTSYM` / `GLDX_BREATHE` / `GLDX_TWISTCHK` /
  `GLDX_HANDDBG`）搬进 `Probes.h/.cpp`，`main.cpp` 1586 → 1447 行。判据是**九种动作与重构前的二进制逐字节相同**、六组探针输出照旧——
  它们是只读 `(Character, View)` 的纯函数，不碰动画本身。
- **消掉 demo 唯一的 `-Wswitch`**：`switch (view.requestAction)` 漏了 `CrouchWalk`（静默落到走路那档的握持值）。补上并让它与 `Crouch`
  共用一组值——蹲下和蹲走是同一个动作的两个时刻，手指不该跳。全量构建 `src/**` 零告警。
- **这条 demo 此前从未在 Linux / Windows 上编过**：v1.7.3 第一次跑三平台矩阵时 macOS 绿、另外两个红，
  报的都不是逻辑错，而是「只有 clang 才容忍」的两类写法——① 头文件靠包含它的 TU 间接带进 `<memory>` /
  `<string>` / `<optional>` / `<algorithm>` 等（macOS 的 libc++ 会顺带拉进来，libstdc++ 与 MSVC 不会）；
  ② `MmdNaming.h` 里一个 `inline constexpr const char* const kEmpty[] = {};` 的**零长数组**
  （clang 当扩展收下，MSVC 直接 `C2466: cannot allocate an array of constant size 0`）。修法是让每个头/源
  **自带**它用到的标准头，并把空槽改成返回默认构造的 `std::span`（不再需要那个数组）。
  教训写在这里而不是只写修法：**「本机能编过」对跨平台是零证据**——上一次成功的 CI 是 2026-11-13，
  而这条 demo 是之后才进来的。
- **取证与结论写回文档**：`AGENTS.md` 的 `anim-rigid` 条目与 `HANDOFF-anim-rigid.md` 补上三条根因的推导、复测数字，以及两条"别再走"的结论：
  下摆锯齿是资产侧（这份资产没给可用信号）、座姿裙摆像平板是 `skirtFlare` 的取舍（扫 0.20/0.12/0.06/0.00，0.12 以下膝盖就开始顶穿裙面）。

### 新增 `anim-rigid`：带骨架与内嵌贴图的 FBX，蒙皮在 GPU 上，走路自己算

- **新增引擎模块 `src/gldx/anim/`（`Skeleton` / `SkinnedVertex` / `SkinnedMesh`）**：`Skeleton` 是 parents-first 的 `Bone{name,parent,inverseBind,restLocal}` 数组 + `Add/Find/RestWorld/ComputeWorld/ComputeSkinning`，rest pose 由 **inverse-bind 矩阵**推导而不是读文件的节点变换，所以“空姿态 == bind 姿态”是构造出来的性质而不是巧合（demo 把它当断言报出来：`--off walk` 回到 bind pose，与走路帧差 3.21% 像素）。`kMaxBonePalette = 64`，与 shade 里的 `uniform mat4 uBones[64]` 由 `static_assert` 钉在一起——rig 长大到超出时是**编译期**失败，而不是运行时读越界。`SkinnedVertex` 刻意不复用静态 `Vertex`：`kMaxBoneInfluences = 4`，loc 0/1/2 = position/normal/uv、**loc 5 = `uvec4` 骨骼索引**、loc 6 = 权重。`SkinnedMesh` 是 move-only 的 GPU owner（`Upload/Draw/valid`），palette 不归它持有——由 `Skeleton` 每帧产出，调用方自己传 uniform 数组。
- **`VertexArray::AttachIntegerAttribute`（`glVertexAttribIPointer` 的包装）**：骨骼索引必须是整数属性。走浮点路径（`AttachAttribute` + 归一化）读出来的是 0..1 之间的插值值，再转 `int` 会指向隔壁骨骼——症状是“模型在动，但肉跟着看不见的骨头走”，而不是任何 GL 错误。这条和 `DrawTransformFeedback` 一样是“只有某个特性才需要”的入口，所以留在 `VertexArray`，没做成通用属性开关。
- **`ModelLoader::LoadSkinned` + `LoadedSkinnedModelData` / `SkinnedMaterial` / `SkinnedTexture`**：静态路径 `Load` 原样不动，新函数返回 `meshes + skeleton + materials + meshMaterial + textures + missingTexturePaths`。它在工作线程（无 GL）里做四件各自会静默出错的事，注释里逐条写了病因：① **把每个 mesh 节点的场景变换烘进顶点**（法线走 inverse-transpose）——assimp 给的是节点局部空间的顶点，而 cluster 的 bind 矩阵在 bind 场景空间，这份资产是 Z-up 且 Y-up 转换停在 mesh 节点上，不烘就是骨架与皮差 90°；② **父级按名字从节点树取**——这份 FBX 的 `aiBone::mNode` 全是空的，只沿 mNode 爬会得到一具**全平的骨架**，而平骨架在 bind pose 下画得完美无缺，只有动起来才暴露成“脚不跟着腿”，所以 demo 另打一行 `hierarchy: 1 root bone(s), depth 8, foot chain 4 -> 5 -> 6` 自我举证；③ **贴图从文件内嵌字节解码**（`scene->GetEmbeddedTexture` + `stbi_load_from_memory`，压缩 `mHeight == 0` 与非压缩 ARGB 两条路都处理）——材质指向一个磁盘上并不存在的 `".fbm/"` 目录，只回路径的契约会把一个贴满图的身体报成裸模，所以 `SkinnedTexture` 直接带 `Texture2DDesc` 像素并按用途定 `desc.srgb`（只有 albedo 是 sRGB）；④ **v 只翻一次**（assimp 的 UV 以左下角为原点、解码后的首行在上，漏翻就是镜像采样）。另有两道守门：超过 `kMaxBonePalette` 的 rig 直接 `std::unexpected`，完全没被加权到的顶点打一条告警并挂到 bone 0（比静默塌到原点好）。
- **新增 demo `src/demo/anim-rigid/`（`main.cpp` + `Shaders.h`，可执行 `anim-rigid`）**：参考资产 23 骨骼 / 17 skinned mesh / 36443 顶点 / 17531 三角形 / 身高 1.64 m / 四张 PBR 图内嵌（最大 4096²），**零 `AnimationStack`**——所以走路是程序化的：绕**世界**轴的旋转经每根骨骼的 rest world 矩阵折进它的局部系，而“哪个方向是上/横向/前向”在加载时从骨骼位置**量**出来，不是常量。步态按“支撑相 60% + 摆动相 40%”两段曲线写（支撑相髋角线性后扫而不是缓动，脚钉住时骨盆是匀速越过它；膝屈峰值放在摆动前段——`--on report` 的采样显示摆动腿鞋底在 `p=0.688` 抬到 0.177 m、到 `p=0.750` 移到身体下方时已降到 0.088 m，这个不对称正是“不像正步走”的来源）。绑定姿态是 T-pose，所以手臂先降到 A-pose 再摆——在 T-pose 上绕横向轴“摆”是让手臂绕自己长度自转，画面上等于没动。 **这一处被用户当场打回两次**：先降到 1.45 rad（83°，几乎垂直）时手腕落进裙子锥体里（肩 x≈0.17、腕 y≈0.85 那圈裙半径≈0.21、腕在≈0.20），“手和裙子穿模”；而且手是两连杆钟摆的末端、朝向永远不变，读起来是“手不动”。现在的值是 `armDown` **1.05 rad（60°）** + `elbowBase` 0.55 + 0.05 rad 前臂外展（间隙只能靠外展拿，再往前屈肘只会更贴近裙面）+ 三处远端旋转：锁骨前伸 ±0.045、腕屈 0.14 起手 / 0.16 滞后、腕偏 ±0.07——这套绑定手部**一根骨骼都没有**，腕就是全部。裙摆蒙在大腿上，所以同一次修改把 `hipSwing` 0.36→0.33、`kneeSwingFlex` 0.80→0.72、`armSwing` 0.46→0.38 一起收敛，`stanceEnd 0.60` 与 treadmill 公式不变。**骨盆高度不是手写的 bob**：每只脚取脚跟与脚掌两个接触点（bind pose 下一次取好，之后由 foot/toe 骨骼带着走），摆完姿势后找最低的鞋底点，再把整个 palette 平移同样距离，于是“一个周期沉两次、双支撑最深”是解出来的；HUD 直接把求解结果打成毫米（默认 `ground: pelvis  +9.4 mm | lowest sole  +0.0 mm`，而 `--off ground` 同一帧是 `lowest sole -13.0 mm`——脚陷进地板 13 mm，因为刚性链在 `p=0.000` 无法让两只脚同时贴地，求解器只能把前脚脚跟抬起约 6 cm，这是没有 foot IK 的诚实残差），前一版手写 bob 的症状正是腿在剪式摆动而脚底始终贴平地面。treadmill 的周期由腿长与髋摆幅推出（`4*legLength*sin(hipSwing)`，参考资产 1.17 m），地面滚动与步频共用这一个数，所以 `--speed` 改的是**步频**不是步幅（脱钩就是脚在地上打滑）。
- **两处只在 Apple GL 上才现形的坑，按约定钉进注释**：① 四个 sampler 每次 draw 都绑完整贴图，文件缺哪种图就绑 1×1 哑元（白 albedo、平法线 `(128,128,255)`、白色标量两种）——active sampler 指向不完整贴图时驱动会**丢掉整个 draw**，画面表现是“模型不见了”而不是“贴图黑了”；② 这个 3D pass 在 `Execute` 开头自己设深度测试/深度写/剔除/关混合，因为 `SpriteBatch::End()` 只恢复 blending，从上一帧 HUD 继承状态会在深度测试与剔除都关着的情况下画，症状是角色自己的内面透出来、看着像蒙皮坏了。
- **资产不入库**：`.gitignore` 末尾加整树 `*.fbx`（含一句指向 `doc/user/10-demos.md` 的注释）。默认路径 `src/demo/anim-rigid/demo_should_be_ignored.fbx` 只是投放位，读者自备“带骨架 + 带蒙皮权重”的文件或用 `--model PATH`；加载了什么一律打在 stderr 上（`23 bones, 17 meshes, 36443 verts (17531 tris), height 1.64 m, palette 23/64, bind check 4.768e-07` 与 `textures: albedo yes, normal yes, metallic yes, roughness yes (up to 4096x4096 px); 0 unreferenced map path(s)`），不靠猜。
- **验证**（全量重编过：`cmake --build cmake-build-Release --clean-first` 之后 `grep -E 'src/(main|demo|gldx)' | grep -iE 'warning|error'` 无输出，即自有源码零告警；`output/anim-rigid` sha256 前 16 位 `de064e610a731537`——那是**腕/锁骨修复之前**的二进制，下面每个数字都来自运行它；修复后同一度量重测的结果见上面“手部僵硬”那条）：`./output/anim-rigid --quit-after 3` 退出码 0，stderr 三行如上；`--on report` 额外打 16 行步态表（相位 / 左髋膝踝 / 两条腿的鞋底高度），`--help` 的 features/options 与代码里的 `Flags` 一致（`hud,walk,ground,wireframe,maps,normalmap,report` + `model,speed,fov,yaw,pitch,distance,freeze-at,target-y`）。逐像素取证在 2560×1520 上做，且 **A/A 先行**：`--off hud --freeze-at 2` + `GLDX_SNAPSHOT_AT=3.0` 连跑三次，BMP `cmp` 逐字节全等。之后 `--off walk` 与基线差 **3.21%** 的像素（阈值 >8/255，最大通道差 **228**）、`--off maps` 差 **3.44%**（最大 **231**，证明那四张图确实来自 FBX 内嵌字节而不是着色器里的颜色）、`--on wireframe` 差 **62.72%**（最大 **237**，但它把地面也画成线框，所以只是“整幅画面被改画了”的度量）。draw 数读 HUD 那一行：默认 **18**、`--off ground` **17**（正好少掉地面网格那一次）、`--off walk`/`--off maps`/`--off normalmap` 都还是 **18**——走路与贴图开关改的是姿态与 uniform，不是提交次数。顺带记账一条会毁掉所有 A/B 的时序前提：**快照时刻必须晚于 `--freeze-at`**，实测 `GLDX_SNAPSHOT_AT=2.0` 配 `--freeze-at 2` 会拍到时钟还在跑的那一帧，同参数两次运行差 **64%** 像素（2509904/3891200）——不是渲染不确定，而是取景取早了，这条已进 `AGENTS.md` 与画廊。另外这些开关**只认 `--on`/`--off`**（`--off ground` / `--on wireframe`），写 `--walk`、`--ground` 会被 `Flags` 报 unknown argument；`--on report` 只往 stderr 打步态表，画面里出现的数字都在 HUD 面板上。
- **已知未覆盖**：demo 只接受 assimp 能读的单文件资产，没有 glTF 的 `.bin` 外链路径承诺；HUD 的 fps 行仍是 `--off hud` 之外唯一的逐帧变量，所以逐像素对比必须先关面板（已写进画廊的取证段）。原先记在这里的两条缺陷都在本轮修掉了，不再是“已知”：`--off normalmap` 实测有自己的足迹（2560×1520 上 **2.88%** 像素、最大通道差 **147**，不是 `uHasNormal` 上的死分支）；`main.cpp` 顶部注释已补齐七项 features / 八项 options（见下一条）。还留着一条**不假称已修**的：走路时裙摆有一道撕开的三角翻片——**蒙皮权重没有在髋与腿之间过渡**：那圈下摆顶点的**主导**影响是大腿骨，于是它们按全权重绕髋旋转、而不是在髋与腿之间混合，所以翻片保持形状、像一块刚体三角被拖到锥体之外（不是被拉长）；`--freeze-at 0.9` 与 `3.4` 都在、bind pose（`--off walk`）里没有；与“刚性两连杆无法同时踩平两只脚”同类，是权重问题而不是姿态代码，解法是补一条裙骨（本资产没有）或重刷权重，调 `hipSwing` 只会让裂口换个位置。
- **修一个用户可见的 bug：手部僵硬**——`ClassifyRig()` 填了 `armUp`/`legUp`/`foot`/`toe` 却漏了 `rig.hand[2]` 与 `rig.clavicle[2]`，两者停在 `-1`；而所有腕/肩旋转都写成 `rotate(rig.hand[s], …)` / `rotate(rig.clavicle[s], …)`，`rotate()` 见 `bone < 0` 直接返回 ⇒ **此前每一帧里的腕屈、腕偏、锁骨前伸都是空操作**，参数看着“已经调好”，手却是刚性的（这也解释了为什么上一轮改完角度用户仍说手僵）。修法是把 `LeftHand`/`RightHand`/`LeftShoulder`/`RightShoulder` 和手臂链一起按名字查出来（本资产 `hand = {22, 14}`、`clavicle = {16, 11}`），**不是再加一个旋转**：先让已有的旋转真的落在骨头上。`--freeze-at 0.9 --yaw 0.9 --pitch 0.12 --distance 2.4` 下近侧手掌现在会张开并转向（旧二进制是一只刚性连指手套）。**并且这个 bug 现在是可复现的一行断言**：`--on report` 多打一行 `[anim-rigid] rig: 20/20 slots bound`，任何一个槽位没解析出来都会被点名（坏构建上是 `; unbound: hand.L hand.R clavicle.L clavicle.R`）——教训比功能重要：**静默降级比崩溃更难查，所以给降级路径补一条出声的断言**；换一套骨骼命名不同的资产，今后是“当场报出未绑定的槽位”，而不是再画一只僵硬的手。改动只在 `src/demo/anim-rigid/main.cpp`，`src/**` 零告警，修复后的构建 sha256 前 16 位 `c8bccb3b5ac44149`，最终二进制是 **`e171a9020a734afc`**（两者之间只多了一条 `--on report` 的 rig 诊断行，不碰 shader/姿态/draw 路径；实测两个构建的基线 BMP 逐字节相同，`md5 bbf2e477d46e5695f107164135c618d8`，所以下面的像素数对最终二进制同样成立）。修复后同一度量重测：`--off walk` **3.20%**（原 3.21%）、`--off maps` **3.44%**、`--on wireframe` **62.72%**，A/A 仍逐字节全等。
- **文件头注释同步补写（comment-only：这一次改动没有碰代码，当时二进制仍为 `de064e610a731537`；随后腕/锁骨修复重编出 `c8bccb3b5ac44149`，再加一条 rig 诊断后是最终二进制 `e171a9020a734afc`，见上面那条 bug 记录）**：`main.cpp` 顶部那块注释原本是整个文件里最老的一份文档——只列了 `hud, walk, ground, wireframe` 四项 features 与七个 options，还写着 `Esc quits` 而 `F` 早已是线框键。本轮补齐七项 features（写明 `--walk` 是 unknown argument 而不是开关）与八项 options（说明 `report` 存在的理由：一个周期的关节角是 HUD 那张“本帧快照”表达不了的东西；说明 `--target-y` 存在的理由：它是手臂/手掌间隙取证能成立的前提），并把“三处主张都是量出来的、不是眼看出来的”写成正文——`textures:` 打 stderr 证明贴图真的来自文件、HUD 的 draw 数与地面求解毫米数、`--on report` 的步态表；最后补上取证纪律：`GLDX_SNAPSHOT_AT` 必须**晚于** `--freeze-at`，写同一个值会拍到时钟还在跑的那一帧，两次同参数运行因此不同，读起来像渲染器不确定，实际是取景取早了。
- **文档同步**：`doc/user/10-demos.md`（§2 新增 `anim-rigid` 画廊节 + 索引行 + §2 引言“四个→五个 HUD demo”）、`doc/user/README.md`（覆盖矩阵四行：骨架与 GPU 蒙皮 / 绑定姿态的来历 / 内嵌贴图的资产路径 / 程序化动画）、`AGENTS.md`（demo 计数 27→28、可执行 28→29；文件地图新增 `src/gldx/anim/` 与 `src/demo/anim-rigid/`；`core/` 行补 `AttachIntegerAttribute`；`ModelLoader` 条目补 `LoadSkinned` 与三处资产坑）、`doc/developer/design.md` §10（目录树新增 `anim/` 与 `anim-rigid/`，`text|assets|debug` 行补 `LoadSkinned`）、`doc/user/2a-window-input-cli.md` §8.1（开关总表新增一行）。

## v1.7.1

本版只修 Windows CI 与自有源码告警，不改任何引擎行为：v1.7.0 的跨平台 action 从第二轮起就碎在 MSVC 的 named module 边界上，先后表现为 C1605（对象写出器）、C2011/C2572/C2953（导入方环境不一致）与 C5202（定义放错 fragment）。三处都已在 clang 侧看不见、只有 Windows 能判定，因此每一条都在 action 里做过对照取证。三个平台的 `GLFW_Template` 与全部 27 个 demo 现已同一条提交上全绿。

### 修复自有源码最后一条 MSVC 告警：`C5202` 把定义从 global module fragment 里搬走

- **现象**（run 42825435241，三平台首次全绿的那一场）：Windows job 通过、532 步全部走完，但自有 `src/**` 还剩一条告警——`src\gldx\util\Screenshot.cpp(26): warning C5202: a global module fragment can only contain preprocessor directives`。它和 C1605/C2011 同源：都是“模块边界上放错了东西”。
- **根因**：`gldx::EncodeScreenshot` 的定义体被写在 `Screenshot.cpp` 的 **global module fragment** 里。当初的理由是对的（`gldxwin` 要调它，符号必须两侧都附着在 global module，否则 mangling 带上 `@gldx` 就链不上），但 GMF 只允许预处理指令（`[module.global.frag]`），函数体不是。把它挪进 `module gldx;` 之后的 purview 也不行——clang 立刻报 `declaration of 'EncodeScreenshot' in module gldx follows declaration in the global module`，正是那条注释里写死的规则。
- **修复**：借仓里已有的先例（`third_party/stb_image_impl.cpp` 就是“普通文本 TU，链进 gldx 静态库但绝不进导出面”），新增 `src/gldx/util/ScreenshotHook.cpp` 作为非模块 TU：它 `#include "gldx/util/ScreenshotHook.h"` 并定义 `gldx::EncodeScreenshot`，于是符号以全局模块的形态进入静态库，`gldxwin` 侧的同一条声明照样匹配得上；`stb_image_write` 仍然只是 `gldx` 的私有依赖。`Screenshot.cpp` 现在只在自己的 GMF 里 include 那个头（声明），purview 里照常留 `CaptureScreenshot`。
- **验证**：全量构建自有 `src/**` 告警 0；`Window::CaptureScreenshot` 端到端跑通（`./output/glass_water --off hud --snapshot /tmp/hook_verify.png --snap-at 2` → 1600×1200 PNG，476 KB，`file` 认作 `PNG image data, 8-bit/color RGB`），证明跨库那条 hook 在运行期也真的被调到，不只是链接过。

### 修复 Windows 下一道墙：模块与导入方的编译环境不一致（C2011 重定义风暴）

- **现象**（run 42798303106，别名修复之后）：`fatal error` 没有了，`glass_water` 与 `night_forest` 的 HUD TU 都编译通过，构建第一次走到第 498 步 `src/demo/voxel_terrain/Hud.cpp`——此前每一轮都在 486/491 就死，这个 TU 从未被编过——在那里碎成 `error C2011: 'glm::qualifier': 'enum' type redefinition`、C2572、C2953，紧接着 `<vector>`/`std::vector` 也全套重定义。别名修复只是拆掉第一道墙，这不是同一个 bug。
- **根因**：模块方的编译环境与导入方不一致。`gldx`/`gldxwin`/`gldxcli` 三个库里 `/utf-8` 是 `PRIVATE`，它带出的 `_UTF8` 被 MSVC 烘进 `.ifc`；30 多个 demo/可执行导入方都没有这个选项，于是**每条 import 都报一条 C5050**（那场构建共 114 条，日志里逐条带源文件路径）。环境一旦不一致，导入方再文本 `#include` 模块已经挂到 global module 的同一批头（`gmf.hpp` 预包含的 glm 与常用 std），MSVC 就把同一批实体当作第二次定义，报出来的是一整棵树的重定义，而不是“这是同一个类型”。
- **为什么偏偏是 `voxel_terrain/Hud.cpp`**：它是唯一一个把 `#include <glm/glm.hpp>` 放在 `import gldx;` **之后**、且中间只隔一个 `Hud.h` 的 demo HUD TU；`glass_water`/`night_forest` 在 import 与 glm 之间还夹了 `<algorithm>/<cstdio>/<string>/<vector>`，恰好绕开了这个顺序。这类“靠邻居的 include 顺序活着”的写法本身就是隐患，所以三个文件一起改成统一形状。
- **修复**（两条，都不删依赖、都不动引擎行为）：
  1. `/utf-8` 从三个模块库的 `PRIVATE` 升为 **`PUBLIC`**（`src/gldx/CMakeLists.txt`、`src/gldxwin/CMakeLists.txt`、`src/gldxcli/CMakeLists.txt`；`/bigobj` 保持 PRIVATE），导入方经由 `target_link_libraries` 继承同一环境，C5050 从 114 条降到 0，环境不一致这一整类间歇性失败按构造消失。顺带把 `GLFW_Template` 漏掉的 `/bigobj` 补上（AGENTS.md 早已把“自有目标都带 /bigobj”写成策略，实际只有 demo 有）。
  2. 三个 demo 的 `Hud.cpp` 统一成 `src/main.cpp` 的形状：global-module 头（glm 与常用 std）**全部 include 在 import 之前**，只有依赖导入类型才声明的 `Hud.h` 留在 `import gldx;` 之后。
- **本地验证**：Homebrew clang 23 Release 全量构建 exit 0、自有 `src/**` 告警 0、28 个可执行不变；三个受影响的 demo（`voxel_terrain`/`glass_water`/`night_forest`）`GLDX_SNAPSHOT` 回读均非空（抽样颜色 2815/1734/3494 种），末帧回归行不变（`47 blend submissions, 79 total draws` / `5 world draws / 1406 instances, 0 capture faces, env FBO capture`）。clang 对这两条都无感（它容忍环境不一致，也不因 include 顺序重定义），所以 C2011 是否真的消失只能由 Windows action 判定。
- **约定落文档**：AGENTS.md 不变量 7 改写成“global module 类型必须 include 在 import 之前 + `/utf-8` 是模块库的 PUBLIC 要求”；`src/gldx|gldxwin|gldxcli/CMakeLists.txt`、`src/demo/CMakeLists.txt`、`src/CMakeLists.txt`、`doc/developer/release.md`、workflow 探针注释同步记下第六轮取证。**任何 Windows 失败先看有没有 C5050**——它比错误码本身更接近根因。

### 修复 Windows `C1605`：删掉 demo HUD 对引擎色常量的本地 constexpr 别名

- **根因**（run 42781895430 的 B 族对照矩阵，两个 TU 一致）：会 `import gldx` 的 TU 里，`constexpr glm::vec4 kDim = Hud::kDim;` 这类命名空间作用域别名一旦被 ODR-use，MSVC 14.44 的 .obj 写出器就在“导入方欠这个变量的定义”这一步失控到 4 GB 上限。对照：最小失败前缀上删掉那一句调用（别名声明仍在）→ 过（5595/5613 字节）；实参直接写 `Hud::kDim` → 过（6712/6730 字节）；别名包 prvalue、函数内非 constexpr 副本、函数内 const 引用、char 数组换字符串字面量（全都仍 ODR-use 别名）→ 一律 C1605。所以触发的是 **ODR-use 而非声明本身**。A 族 `delete all N sites` 仍 C1605 也由此解释：它只删精确同形行，其余调用点仍在 ODR-use 别名。
- **为什么直接写导入常量就没事**：`Hud::kDim` 是类内 `static constexpr`，C++17 起隐式 inline，定义在模块自己的 TU 里发出；导入方绑到那个已有符号，什么都不用发。本地别名则是导入方自己新造的一个静态存储期变量，定义得由导入方发——写出器正是在这一步失控。
- **修复**：删掉 `src/demo/glass_water/Hud.cpp` 与 `src/demo/night_forest/Hud.cpp` 各三个别名，全部实参直接写 `Hud::kFg/kDim/kWarn`。归一化源码比对（去注释、去别名声明、裸角色名映射到 `Hud::kX`）证明两文件与 HEAD 逐行相同、颜色角色序列逐处一致（23/29 处），即语义无操作。
- **本地验证**：Homebrew clang 23 Release 构建 exit 0、自有 `src/**` 告警 0；`glass_water` 与 `night_forest` 均 `--freeze-at 2 --quit-after 4` 出图（BMP 回读），末帧回归行不变（`47 blend submissions, 79 total draws` / `5 world draws / 1406 instances, 0 capture faces, env FBO capture`）。clang 无此限制，故 C1605 本身的判定只能来自 Windows action。
- **约定落文档**：AGENTS.md「约定」与「报错 → 修复」、`src/demo/CMakeLists.txt`、`doc/developer/release.md`、workflow 注释与探针头注里“未定位 / known, not fixed”的过期结论全部改为已确诊；规则＝会 `import gldx` 的 TU 不给导入的 constexpr 类类型常量起本地别名，在用点直接写 `Hud::kX`。

### Windows 仍碎在 `C1605`：`/bigobj` 的猜测被 action 证伪，改为在 CI 里取证

- **现象不变**：`fatal error C1605: compiler limit: object file size cannot exceed 4 GB` 只打在 `src/demo/glass_water/Hud.cpp`（218 行）与 `src/demo/night_forest/Hud.cpp`（230 行）两个 TU 上；引擎侧 `src/gldx/text/Hud.cpp`、`src/demo/voxel_terrain/Hud.cpp`（46 行）与其余 demo 全部通过。fail-fast 关闭，所以 Linux / macOS 照样绿，`Create Release` 被 skip。
- **上一轮写下的因果是错的**：曾把报错里的 4 GB 读成 `/bigobj` 的节地址容量 2³²（默认 65,279），断定“先耗尽的是节表不是代码”，并给自有目标加了 `/bigobj`。run 42760865230 直接证伪——日志里两个失败 TU 的 `cl.exe` 命令行已带 `/bigobj`，错误码与文本一字不差。这条记录留在仓里，是为了留下“错误的诊断是怎么被推翻的”，不是留一个可复用的结论。
- **“TU 太大”这个解释也站不住**：同仓里 `night_forest/main.cpp`（27 KB）与 `glass_water/main.cpp`（18 KB）比这两个失败文件大，同样 `import gldx;` 并包含 `Hud.h`，却编译通过；四个 demo 的 HUD TU 里最小的 `voxel_terrain/Hud.cpp` 也过。因此触发点在这两个文件正文里的某种构造，而不是体量。
- **抬工具链不是出路**：`windows-latest` 已升到 VS 18（MSVC 14.51），其 named modules 在 `import` 侧会触发 STL 头 C2572/C7571 重定义风暴，故 job 钉死 `windows-2022`（MSVC 14.44.35200）——见「CI / 发布」既有记录。
- **本轮真正做的事是把取证安排进 CI**：Windows job 增加 `if: failure() && matrix.os == 'windows'` 的探针步骤，用 `ninja -t commands` 取回失败 TU 的原始命令行，就地按变体重编（含/不含 `/bigobj`、`/Ob1`、`/Zc:inline-`、`/Os`，另加两段只保留“导入 + 别名 + AddLine”骨架的最小探针源文件），单文件编译只需几十秒，预期一轮就能定出是哪一类限制（这个预期第一次执行就落空了，见下两条）。`/bigobj` 保留，但理由退回它本来站得住的那条：对 C1128 的廉价保险。
- **再排除一条**：「一次导入多个模块才会撞线」也不成立。这轮拿 job 日志里每条 C5050 自带源文件路径这一点（并行输出会交错，但消息里的路径不会认错）做了成败对照：18 个 demo 源文件都导入 gldxwin（其中一部分再加 gldxcli），而整场构建只有两个 obj 失败——就是那两个 HUD TU，`glass_water\main.cpp` 这类多模块 importer 全在通过的那一边。顺带记下这个环境不一致：模块提供方带 `/utf-8`、消费者不带，于是每个 importer 都报 `_UTF8 is defined in module command line and not in current command line`——它是 C5050 警告的既有来源，不是本轮新增，也不构成 C1605 的差别（探针里加 `-D_UTF8` 变体专门验这一轴）。
- **探针第一轮（run 42762856818）自己没跑出数据**：Linux ✓、macOS ✓、Windows ✗，而每个 TU 的六个变体全部 `rc=127`（共十二行）。原因是 `ninja -t commands` 交回来的行首是 `C:\PROGRA~1\...\cl.exe`，Git Bash 把反斜杠当转义吃掉，编译器一次都没被调用。这轮修的是取证工具而不是结论：整条命令行先做 `\`→`/` 归一化、关掉 MSYS 的参数路径改写（`MSYS_NO_PATHCONV` + `MSYS2_ARG_CONV_EXCL`），并且只要某个变体没走到编译器错误就把日志头三行打出来——静默失败的探针比没有探针更坏。同时把取证面从「flag 变体」扩成「flag 变体 + 前缀二分」：按语句边界把 `glass_water/Hud.cpp` 截成若干前缀、合成闭合花括号后逐个编译，用来看 C1605 从哪一行开始存在（截到语法不完整的行会被标成 `other error`，不会被误读成通过）。脚本自身的控制流用 mock `cl` 与 mock `ninja` 在本地跑通；真实矩阵仍需 action。
- **探针第二轮（run 42765315428，master 40e63a3）终于拿到数据**，并把病因从“环境变量”扫到“正文”：Linux ✓、macOS ✓、Windows ✗，而每个 TU 的六个 flag 变体（baseline / 去掉 `/bigobj` / `/Ob1` / `/Os` / `/Zc:inline-` / `-D_UTF8`）全部一字不差地报 C1605——flag 这一轴整体是死的；只保留 `#include Platform.h + import gldx; + Hud.h + STL + glm`、函数体为空的骨架 TU 编成 1478/1482 字节通过——导入本身不是墙；`glass_water/Hud.cpp` 的前缀二分（49 个候选切点、每 4 个取一个）在 L85 过（obj 5595 字节）、L97 起全部失败（L129…L216 无一例外）。最有用的一列不在脚本的设计里而是附在时间戳上：**所有失败的前缀都花 11.1 s，所有通过的前缀都只花 1.2 s**。耗时不随代码量增长，就不是“尺寸上限”的形状：要么存在一个语句一旦加入就让写出器冲向 4 GB 墙的触发点，要么 cl 在一个它算不出来的值上直接报上限。同时这也给上一轮的“体量”说法补上了定量反证：L216 比 L97 多一倍正文，而两者失败得一模一样。
- **本轮（取证工具的第三版，不是结论的第三版）不再抽样**：把每 4 个取一个的前缀扫描换成对**两个** TU 的精确二分（log2(49) 次编译而不是 13 次，并且同时处理“截到语法不完整的行”这种不确定行：向通过端走最多 3 步，绝不把它当成结果）；日志里原样输出最小失败行号、最后一个通过行号与两者之间的**语句原文**；再加三项从未改变过的探针——isolated（只把这几句放进函数体、删掉其余正文，区分“就这一句”与“只能和前面的代码一起才成立”）、`/Od /Gw /GS-`（前面六个变体只动了内联与尺寸方向，优化器本体从未被当作变量）、带看门狗的 `/Fa` 汇编清单（直接问编译器“你到底在写出什么”：清单膨胀 = 喂给写出器的就是垃圾，清单小而 obj 失败 = 失控只在写出器内部）。看门狗默认 3 s（按实测写出速率约 1 GB）并在步骤末尾扫掉所有 `probe_*` 中间产物——这一步跑在已经吃完盘的 runner 上。`set -uo pipefail`、`bash -n`，再把这套 mock 固化成入库的 `scripts/msvc-object-probe-selftest.sh`（假 `cl.exe` 按源文件行数判成败、给 `/Fa` 就无限写清单，真实 `src/demo` 树提供切点；断言覆盖“每一行都必须带结论”“两次二分都必须收敛”“`probe_*` 中间产物必须为 0”），一轮 action 才只花在拿数据上而不是探路上。
- **这个自测第一天就抓到一个能把 runner 盘写爆的缺陷**：`/Fa` 的看门狗原本用 `timeout`，而 `timeout` 信号发给的是那层 bash 包装进程，真正在写清单的是它的子进程 `cl.exe`——探针报告“已完成”之后文件还在长大（本地一次跑出 2.1 GB）。现改为手写看门狗加 `kill_tree`：Windows 用 `taskkill //F //T //PID`，其他平台沿 `pgrep -P` 递归杀到叶子再杀父进程（否则本地验证的性质比 runner 上依赖的弱），末尾再延迟一次 `rm` 兜住被杀前冲刷的最后一块缓冲。selftest 里对应的断言也从“清单有字节数”升级成“必须正好是 `rc=124`”——别的返回码都意味着看门狗放过了这个失控写出器。
- **探针第三轮（run 42770837956，master 541d66f）交回了行级答案**：Linux ✓、macOS ✓、Windows ✗，而两个 TU 的精确二分各自收敛到**同一句** `hud.AddLine(buf, kDim);`——`glass_water` 在 L85 过、L86 碎，`night_forest` 在 L56 过、L57 碎。上一轮那个 12 行窗口是抽样误差，不是真的不确定区。另外三列：`min /Od`、`min /Gw`、`min /GS-` 一律仍报 C1605，所以优化器这一轴和 flag 那一轴一样是死的；`/Fa` 清单在 3 s 看门狗里只写出 **285 字节 12 行**，内容停在 `include listing.inc` 与 `_BSS       SEGMENT` 这种头部——还没开始产指令就撞墙了，所以“喂给写出器的是垃圾”不成立，失控在写出器自己那侧；isolated 变体给出 `other:C2065`（删光其余正文后 `buf`/`kDim` 不在作用域），这是探针手法自身的限制而不是结论。
- **本轮新轴：替换矩阵**。二分能回答“是哪一句”，但“是哪一句”不可操作——可操作的是“这一句的哪个性质写不出来”。于是改成在**完整 TU** 上只重写那一小段区域，每行只改一个性质：删句（对照：删掉后整个文件必须能过，否则翻转不是这句的）、原样重放、用导入常量 `Hud::kDim` 代替本文件的 `constexpr` 别名、把别名包成 prvalue、函数内非 constexpr 副本、函数内 const 引用、以及把需要转 `std::string_view` 的 char 数组换成字符串字面量。别名表与 char 数组都从源文件里读出来（`alias_decls`），所以换一句也会跟着走；用不上的轴必须显式打印，否则一行没跑会被读成一行通过。这么列的理由仍是一条**观察而不是结论**：两个失败 TU 都写了 `constexpr glm::vec4 kDim = Hud::kDim;` 并把局部名当实参，而能过的 `text_hud/main.cpp` 直接传 `Hud::kDim`、`voxel_terrain/Hud.cpp` 根本没有这层别名——要把“哪些文件会失败”升级成“哪种写法写不出来”，只有一条能编译的矩阵行做得到。每行一次整 TU 编译（约 11 s），两个 TU 加起来不到两分钟。
- **取证工具自身的一个缺陷被本地坐实了**：看门狗第一版用 `timeout`，信号只到 bash 包装进程，真正在写清单的子进程 `cl.exe` 继续跑；这些没被杀掉的假 cl 比 selftest 本身活得久，往**已经删掉的目录**里的清单与日志继续追加（`ls` 看不见，盘一直涨），上一轮遗留的 10 个各已烧 15–23 分钟 CPU，直接把本机盘写满到 `mktemp` 报 no space left on device。现在 Windows 用 `taskkill //F //T //PID`、其他平台沿 `pgrep -P` 递归杀到叶子，selftest 新增两条断言（看门狗必须正好 `rc=124`；跑完后不得有任何假 cl 存活）且 EXIT trap 里先 `pkill` 再 `rm -rf`——删中间产物不够，**进程也是产物**。
- **探针第四轮（run 42777226104，master b91e808）先推翻了自己上一轮的标题**：Linux ✓、macOS ✓、Windows ✗，而替换矩阵的对照行给出 `complete: delete the statement → C1605`（两个 TU 都是）。也就是说“二分找到了写不出来的那一句”是过度解读：前缀家族里加上这一句确实就过线（且那个失败前缀里只有这一处这样的调用），而完整文件里同形调用有 7 处（`glass_water`）与 12 处（`night_forest`），从已经越线的文件里拿掉一处自然什么都不变。两个观察只能合起来读成**充分而不必要**；“每一处单独就致命”还是“整文件是累积越线、AddLine 只是前缀恰好跨过的那一处”，本轮没有数据能区分——那正是新增的 delete-all-occurrences 行要问的。
  矩阵因此拆成两族，且读法不同：A 族在完整 TU 上只能回答“这类语句是否参与”（原样、删一处、删全部 N 处），任何按性质改写的行在这里必然只会说“还是碎的”；B 族在最小失败前缀上按性质改写（改用导入常量、别名包成 prvalue、函数内非 constexpr 副本、函数内 const 引用、char 数组换成字符串字面量），因为那里删掉这一句确实编得回来，delete 行才当得起对照行；对照一旦不过就打印 `CONTROL DID NOT COMPILE`，下面的行只算噪声，不再冒充证据。
- **工具自己也被这一轮抓出来了**：别名表是从源码 grep 的，而旧正则要求 `=` 前恰好一个空格——这些文件把等号对齐了（`constexpr glm::vec4 kDim  = Hud::kDim;`），于是一整条颜色声明轴既没跑出一行也没打提示，因为 char 数组那一轴已经把共用的“有一行跑过”标志置起来了。断言当时写的是“跑过或明确说用不上”的**或**式，正好看不见这种缺口。现在每个轴各自声明可达性，selftest 的假 oracle 阈值钉到 85 行，让假 culprit 与 MSVC 报的是同一句（否则它恰好落在一个两处都够不着的多行区域上，断言又变成空转），并新增三条断言：两族矩阵都必须出现、B 族对照必须在**两个** TU 都编译回来、可达的轴必须各自有行或各自有“够不着”的话。
- **状态（第四轮结束时的快照，已被 Unreleased 顶部的修复条目取代）**：未修复，而且上一轮那句“触发点是一句 `hud.AddLine(buf, kDim);`”现在按证据降级为“**一个充分条件**（在前缀家族里）”。flag、优化器、清单三条轴已全部排除；写出器在产第一条指令之前就失控已经由清单字节数确认；剩下的分叉是“这些同形调用逐条致命”还是“整文件累积越线”，以及 B 族里哪一种写法编得回来。v1.7.0 的 Windows 制品仍不存在（Release 被 skip），本轮改动全在取证工具与文档；本地 clang 侧 exit=0、自有 `src/**` 告警 0 条，`scripts/msvc-object-probe-selftest.sh` 28 项断言全过——但那只证明工具的控制流跑得对，矩阵的结论仍只在 MSVC 上成立。

## v1.7.0

### 字体光栅换成 FreeType（子模块 + 可选依赖），并把四个 demo 手抄的 HUD 版面收敛成引擎侧 `gldx::Hud`

- **`third_party/freetype` 成为第四个子模块**（upstream `https://gitlab.freedesktop.org/freetype/freetype.git`，钉在 `c4a3c18`），由新文件 `cmake/FreeType.cmake` 以 `GLDX_ENABLE_FREETYPE`（默认 `ON`）受控：静态、`FT_DISABLE_ZLIB/BZIP2/PNG/HARFBUZZ/BROTLI/HVF` 全 `TRUE`（仓内只要字形光栅， `.ttf/.otf/.ttc` 都在 FreeType 内建领域，不吃外部编解码器），并**补上 `Freetype::Freetype` ALIAS**——上游只建 `freetype-interface`，不建那个被广泛引用的别名。子模块缺失时给一条带 `git submodule update --init` 的 `FATAL_ERROR`，不静默降级。`src/gldx/CMakeLists.txt` 以 `PRIVATE` 链它，`OFF` 时定义 `GLDX_NO_FREETYPE`。
- **`gldx::Font` 现在是双后端，且这是构建选项而不是 API 选项**（`Font.cpp` +239 行、`Font.h` +42 行）：FreeType 光栅为主，stb_truetype 保留为 fallback，两后端把度量写进**同一组字段**，所以 `TextRenderer` 与 `Hud` 的排版代码里没有一行 `#ifdef`。新公开的 `Font::backend()` 报告当前是谁；新公开的 `Font::LoadSystem(pixelSize)` 把“这台机器上有哪张 TTF”收进引擎，返回 `std::expected`，三成品 demo 里各自 12 行的 `kFontCandidates` 数组与它的 5 行 `extern` 声明因此被删（`night_forest`/`glass_water`/`voxel_terrain` 各一份，共 3 份副本）。`LoadFromFile` 仍是合法公开 API，其余 20+ 个 demo 本轮不动。
- **新增引擎侧 `gldx::Hud` + `gldx::HudPass`（`src/gldx/text/Hud.{h,cpp}`，149 + 177 行）**：行列表、按最宽行自 sizing 的半透明面板、四角锚定、右对齐测量、行高推进、屏幕中心标记（`Marker::Dot/Plus`）与“整块 overlay 只 begin/end 一次批”的记账全搬进引擎。`HudPass::Execute` 先 `Clear()` 再调虚 `Build()`、再 `Draw()`，并在**每条退出路径**上收口 profiler 帧（面板藏着时早退曾让一个帧的时序样本丢掉，所以“按 `H` 看起来像改了时序”这个旧病被钉死）。demo 侧现在只剩 `Build()` 里的行组装：`night_forest` 与 `glass_water` 只剩证据行 / 排序明细行 + 键位行，`voxel_terrain` 删掉硬编码 560×116 面板与手画十字线、改吃 `main.cpp` `snprintf` 好的一个 `std::string`（“下游传 string 接口”的落点）。本轮 20 个文件共 +575 / −390 行（含 `Font.cpp` 的后端新增）。
- **三个颜色常量就是全部调色盘**：`kFg`（这个 demo 在主张的那件事）/ `kDim`（上下文与键位）/ `kWarn`（本帧缺了面板断言的东西），加上唯一的 `kPanel` 底色。此前四个面板各自调 RGBA，同一个琥珀色在不同屏上分别表示“时钟冻住了”和“指针没捕获”。
- **per-line 字号是补出来的能力缺口，不是装饰**：`text_hud` 原代码在一个面板里用 26/20/16 三种字号证明“18 px 的字来自 48 px 图集”，而 `pixelSize` 是 per-section。新加的 `AddLineAt(text, pixelSize, color)` 刻意**不做成 `AddLine` 重载**（两个单参数调用会二义）；`Line::pixelSize == 0` 表示继承 section，面板高改为逐行 advance 累加、顶 inset 与右对齐测量都改用每行自己的字号。`AddBlock`（自带 `\n` 的整块字符串拆行）与 `Align::Right` + `TopRight` 也只有 `text_hud` 会走，所以给它**补上 `--snapshot` / `--snap-at`**，让这几条路径能被截图证明而不是只靠编译通过。补完冒烟跑才发现它缺 `--freeze-at`——面板第一行打印的是实时平滑 fps，而 `t=` 读数与右上循环色都由时间驱动，不可 park 就违反“取证帧必须可复现”这条硬前提，于是照 `night_forest` 的 `animTime` 习语把 `FrameInfo::time` 夹在 freeze 时刻。但要留下口径：这里**没有** `--off hud` 可退（面板本身就是被测对象），所以 `text_hud` 的快照是版面证据与两后端 A/B，不是逐字节基线——实测两次单发 `--freeze-at 3 --snap-at 3.2` 差 34 像素（`magick compare -metric AE`，占 1.79×10⁻⁵），全部落在 fps 那一行。
- **验证**：Release 全量构建自有 `src/**` 零告警（Homebrew clang 23）；三个带取证开关的 demo 的 `--snapshot` 帧逐张目视核对（`night_forest` 15 行证据块 + 5 行键位、`glass_water` 17 行含 7 条排序明细、`text_hud` 三种字号 + 右上右对齐循环色词）。基线截图回归 16 张中 14 张逐字节全等，`24_nf_sky_base` 与 `28_nf_star300` 报 DIFFER：`cmp` 显示差异从 PNG 第一个 IDAT 长度字段开始，而**单发重跑与基线逐字节全等**（`magick compare -metric AE` = 0），即上一版已记账的连跑抖动态（`--snap-at` 按墙钟判定，快照落在哪个帧会飘），不是本轮回归。`-DGLDX_ENABLE_FREETYPE=OFF` 分支单独一个目录配置 + 构建：Summary 正确打 `FreeType: DISABLED (GLDX_ENABLE_FREETYPE=OFF) - stb_truetype font backend`，自有代码零告警，跑出的面板末行变成 `font stb_truetype  48 px bake  95 glyphs  1024x1024 atlas`，与 freetype 版整帧像素差 **0.78%（全在文字区域）**——这个数字本身就是“为什么面板必须把后端写出来”的理由。
- **已知未覆盖**：`voxel_terrain` 没有 `--snapshot`/`--snap-at`（`--help` 只有 `--quit-after/--freeze-at/--yaw/...`），它的 `AddBlock` 与 `Marker::Plus` 只能靠“已在 `text_hud` 证明的同一函数 + 已证明的 `Marker::Dot` 的同分支 else”覆盖，不假称已像素验收。两个构建目录共用 `./output/`，交叉构建会互相覆盖二进制，验完必须重建主配型目录（已做）。`textured_sphere` 仍是手排 `TextRenderer` 面板（自己 `Measure` 量宽 + 写死 92 px 高），是本轮范围外的已知重复。
- **文档同步**：`AGENTS.md`（依赖/子模块/硬前提/文件地图新增 `cmake/FreeType.cmake` 与 `text/Hud` 条目/四个 demo 条目改述/how-to 新增「写一个 HUD」/报错表新增两行/约定新增两条）、`README.md` 两行、`doc/developer/design.md`（§1 新增双后端与“特性层继承 pass 基类”两条说明 + §10 目录树三处）、`doc/user/1-getting-started.md`（依赖表新增 FreeType 行 + Summary 三行 + OFF 逃生与 `-G Ninja` 陷阱）、`doc/user/8-advanced.md` §6（示例从手排改写为 `gldx::HudPass`，要点重写成六条）、`doc/user/10-demos.md`（§2 开新一段说版面归属 + 三个 demo 节 + 索引行）、`doc/user/7-voxel-basics.md`、`doc/user/README.md` 覆盖矩阵两行、`doc/agents/setup-environment.md` 与 `doc/agents/author-program.md`（API 速查新增 HUD 行）。

### CI：Linux job 的 clang 抬到 apt.llvm.org 仍在维护的分支（20 → 23）

- **v1.6.0 的 Linux job 碎在 `Install dependencies (Linux)`**：`apt-get update` 报 `The repository 'http://apt.llvm.org/resolute llvm-toolchain-resolute-20 Release' does not have a Release file.` 并以 exit 100 退出，制品因此没创建（macOS / Windows 两个 job 本身是过的）。同一轮 `ubuntu-latest` 升到 Ubuntu 26.04 (resolute)，但两者只是同期发生：真正的原因是 apt.llvm.org 只发布 `main` + 最近两个 release（现为 22/23），**旧分支会被整条下架**，所以 `llvm-toolchain-<任意 codename>-20` 现在对任何发行版都不存在，钉回 `ubuntu-24.04` 一样拿不到。
- **改法**：`release.yml` 的源行与包名改取 23（`llvm-toolchain-$CODENAME-23` / `clang-23 llvm-23` / `CC=clang-23` / `CXX=clang++-23`），注释里写清“版本号必须跟着维护窗口走”与 exit 100 的具体报错；`AGENTS.md` 的「CI / 发布」新增一条硬约束与解除条件（新工具链能过 named modules 且零告警），`doc/developer/release.md` §3 的 Linux 行同步。顺带修掉该节里“版本号锚点共 6 处（两个 `kAppVersion`）”的陈旧说法：现在是 9 个文件，且清单靠 grep 枚举而不是点名。

## v1.6.0

### `night_forest` 的地面从一张平面长成四档高度场：指导书 `CTerrain` 的现代等价类，外加真能爬坡过堑的贴地漫游

- **`Terrain.{h,cpp}`（新增 181 + 501 行）就是实验指导书那个 `CTerrain` 的现代等价**：`SetSize / InitTerrain / LoadRawFile / GetHeight / GetAveHeight / BuildMeshData` 一一对上，四档 `flat / random / hills / contour`。`random` 是指导书的双重循环逐格掷点，`hills` 是同一份噪声加 `--terrain-smooth` 的几次盒式平均，`contour` 从外部读高度。此前这个 demo 的地面是一张 Plane，指导书要的“地面从双重循环里长出来”和“从 `.raw` / 等高线图读高度”两句都没有落点。
- **`Noise.h`（新增）把草地贴图与高度场合成一份真源**：位混列就是草图那一条。此前会是两套噪声，改不了的旧症状是“地面纹理和地形起伏对不上”——贴图上的草坡与几何上的山脊各说各话。
- **`contour` 档吃两种容器走同一条归一化路径**：16 位小端无头 `.raw`（`--terrain-map height.raw`）与 png/jpg 灰度高度场（走 stb）。`--terrain-levels N` 做指导书那套梯田量化，band 索引取 `min(floor(...), n-1)` 而不是让它过界——不夹紧时 `v == maxH` 会除出第 n 档，台面中心落到 `maxH + step/2`，越出 `Normalise()` 刚承诺的 ±relief/2 包络半个台阶（40 m relief / 5 档实测到 24 m，HUD 会把它报成“比 relief 还高”）。
- **指导书原文有四处它自己没做的，这里逐个补掉**：① `MAP_W` 格网格需要 `(MAP_W+1)²` 个顶点，`Vertex + MAP_W` 那套索引配它自己的 `MAP_W²` 数组会越界并把三角斜切；② 固定管线不会自己生法线，跨 tile 沿用上一次 `glNormal3f` ⇒ 山脊涂成山谷，这里逐顶点算；③ 它的高度恒正（`h..2h`）⇒ 整块地面浮在 y=0 之上，这里归一到 ±relief/2；④ `.raw` 无头 ⇒ 靠 `m_nWidth` 假定尺寸就是越界读，这里校验字节数，对不上就报错回落平面。
- **`heightAt()` 成为全场唯一一处“这个点多高”的答案**，四个消费方都改问它——树根、灯笼柱、木箱路径、漫游相机；第二处“自己算高度”会长成树浮在山头上。地面网格从一张 Plane 换成高度场，uv 仍按整数晶格给，于是草图在任意 relief 下连续不接缝（`groundUvScale()` 交给 pass）。
- **高度场不增加任何 draw 提交**：`Passes.cpp` 全文件对 terrain 的引用数为 0，它替换的仍是地面那一次提交，末行 `5 world draws / 1406 instances` 在四档地形下一字不变——这一行因此可以当回归用。
- **`--on walk` / `G`**：相机沿 seed 决定的行走路径表前进，眼睛高度 = `heightAt` + 1.70 m，爬坡过堑是真发生而不是穿模；HUD 加四行读数（脚下高度、坡度、地形档与尺寸、路径时刻）。测试数据由新增的 `make_heightmap.py` 现生成（闭式函数、无 RNG，重生成逐字节相同），产物只落 `outputs/.tmp/`——仓内 `src/` 不保存二进制资源。
- **验证（口径先说清：逐字节比对只在单发命令下成立）**：Release 构建自有 `src/**` 零告警；默认 `terrain=flat` 时 `heightAt` 返回精确 `0.0f`、地面走原 Plane 路径，天空/箱子线的基线帧单发重跑逐字节全等（`--star-size 128` 那一条连跑 6 次哈希全等于基线）；地形线 42–51 十张帧用固定机位 `--pos-x 0 --pos-y 46 --pos-z 105 --yaw 0.0 --pitch -0.42` 逐字节可复现。以 flat 为参照的像素差 random 74.61%/71.37% max 191、smooth3 66.33%、image 66.80%、raw 66.84%、levels5 55.11%、wire 71.53%、hills 66.06%（可见差均 ≥50%，差异带从天际线 row≈120 起，即“地平线被抬起来了”）；同一座山的两条来源交叉核对——png 与 `.raw` 差 mean 0.226/255、`≥2/255` 仅 1.67%，说明读图与读原始数据落在同一尺度；两条降级实测各打一行 stderr 后回落平面：非法模式名 `--terrain mount`、打不开的 `--terrain-map nope.raw`。
- **已知抖动（不阻塞发布，但记账）**：把十几条取证命令连跑成一个脚本时，每轮失败的张次都不一样（一轮 31/37/38，另一轮 27/28/31/33/38），而同一命令单发 6 次哈希全等；量级是不满 100 个像素、最大 7–10/255，bbox 落在树与雾那一带——那是 GPU 末位级抖动被连跑放大，不是某一帧坏了。指针输入已排除：`Input.cpp` 里鼠标与滚轮各有一道 `if (!in->captured) return;`，demo 侧 CPU 生成路径无线程/原子。结论写进约定：**仓内取证一律单发逐条**。
- **文档同步**：`AGENTS.md` 的 `night_forest` 条目（文件地图补 `Terrain.{h,cpp}`/`Noise.h`/`make_heightmap.py`，关键约定新增“高度场不增加 draw”“梯田 band 必须夹紧”“取证只能单发”三条，CLI features 加 `walk`、options 加 9 个 terrain/walk-radius）、`doc/user/10-demos.md` 的 `night_forest` 一节（新增一整段“地面不必是一张平面”，取证段改单发口径，操作行补 `G`）。

### `release.sh` 的版本锚点改为自动发现：后加的 demo 不再漂在旧版本上

- **硬编码的锚点清单是真的漏了**。`kAppVersion` 住在各个 demo 的 `main.cpp` 里，仓内现在有四份（`glass_water` / `night_forest` / `pbr_showcase` / `voxel_terrain`），脚本原先只点名后两份，连末尾的 stale-anchor 自检与 `git add` 也只用这两处——照现状发版会让 `glass_water` 与 `night_forest` 的 HUD 与 `--version` 停在上一版。这正是这个脚本存在的意义被自己违反了一次。
- **改成枚举而不是点名**：`grep -RlE 'kAppVersion[[:space:]]*=[[:space:]]*"' src/demo --include='main.cpp'` 发现全部锚点，逐文件 patch；旧版本从枚举结果里读，读出不一致时逐条 `WARNING` 报出是哪一份漂了；stale 自检与 `git add` 复用同一份枚举，不再各写一遍清单。注释里写下这条不变量：**每一个会打印版本的 demo 都是一个版本锚点**。
- **验证**：`bash scripts/release.sh 1.5.0` 同版本空跑输出 `current version (from 4 demo main.cpp): 1.5.0`，四个 `main.cpp` + `CMakeLists.txt` + README 三处 + `AGENTS.md` 全部 `unchanged`、`touched in 0 file(s)`，没有版本文件被改写。

### cube 面基表不再是“一种口味”：引擎里“涂进天空的光”和“着色指向的光”第一次落在同一个方向（实测 8°/172° → 0.0–0.1°）

- **错的是 `EnvironmentMap` 自带的那张表**。 OpenGL §8.13 把“一个 cube 纹素代表哪个方向”钉死为“取主轴、剩下的两个带符号分量作 (sc, tc)”，即 `s = (1 + sc/|ma|)/2`；写成每面一个 `{right, up, facing}` 基就是另一套写法。仓内以前有五份：两张面基表（`EnvironmentMap.cpp` 的 `kFaceBasis`、`night_forest/Sky.h` 的一张）加三张 `kCubeFaceTargets` 枚举副本（`EnvironmentMap.cpp` / `TextureCubeMap.cpp` / `night_forest/Passes.cpp`）。其中只有 `Sky.h` 那张符合规范——它是上一轮拿驱动实测出来的。
- **为什么它能错这么久：错表是静默的。** 生成器用一张基写六个面、着色器用**同一张**基读，平滑内容下接缝自洽，没有任何局部症状；坏的是**落点**——被涂进天空的光与着色所指向的光不在同一处，而每个反射面被不同角度滚过它。因此这不是“整体转错了个角度”，是两个独立缺陷：① ±X 两行 `right × up = +facing`，而 GL 约定恒为 `-facing` ⇒ 这两面是**镜像**，不可能是任何合法表的整体旋转；② `+Z` 行写的 `facing` 是 `(0,0,-1)`、`-Z` 行是 `(0,0,1)` ⇒ 符号互换，于是“往后看”的画面被涂进 +Z 面，sampler 往前看拿到的是 172° 之外的天。
- **实测取证（临时 GPU 探针，跑完即删、不进仓）**：`Generate(-sun, 128, 8, 128)` 后 `glGetTexImage` 回读六面，取全 cube 最亮纹素簇的流量加权质心，再用**独立转写**的 §8.13 闭式反投影成方向，与请求方向求夹角。修前：八个请求方向里，±X/+Y 各 8.1°、-Y 8.0°、±Z 两个 171.9°；拿两个真 demo 的方向试——`skybox` 的 `normalize(0.5,0.35,0.4)` 差 **93.4°**、`ibl_environment` 的 `normalize(0.4,0.55,0.3)` 差 **56.9°**。修后：八个方向全部 **0.0–0.1°**（残差就是 128 面的 0.7° 纹素量化），且 +Z 的太阳落在 +Z 面上。这一步同时反证了“驱动遵守规范表”——若规则不是那张表，改完不会归零。推导轴时有个坑：**必须用未归一化的** `raw(s,t)` 相减；拿 normalize 后的角点减中心得的是对角方向，会把一张正确的表误报成六面全 DIFF。
- **收敛为引擎唯一一份**：`src/gldx/texture/TextureCubeMap.h`（在 `export { #include }` 块内，所以自动导出）新增 `kCubeFaceAxis` / `CubeFaceAxis(face, which)` / `CubeFaceDirection(face, s, t)` / `CubeFaceTexelDirection(face, i, j, n)` / `kCubeFaceTargets`，注释里写清闭式、lookAt 语义（“往那一面渲染的相机就是 `lookAt(eye, eye+facing, up)` + 90° 视场”，右手相机的屏幕右 = `cross(facing, up)`）、实测来历和“错表是静默的”。那五份副本全部删除：`EnvironmentMap.cpp` 的 `kFaceBasis`+`kFaceTargets`（三处 attach、九处 `Set("uRight"/"uUp"/"uFacing")` 改为消费引擎表）、`TextureCubeMap.cpp` 与 `night_forest/Passes.cpp` 的 `kFaceTargets`（后者的注释本来就在自述“引擎表住在匿名命名空间里所以 demo 只能自己抄一份”）、`night_forest/Sky.h` 的整张表与三个 helper（改为 `using gldx::CubeFaceAxis` + `using gldx::CubeFaceTexelDirection`，demo 侧只留一个纹素中心包装）。全仓现在没有第二张 cube 面基表。
- **视觉 A/B**：受影响的四个 demo（`pbr_showcase`/`voxel_terrain`/`skybox`/`ibl_environment`）里只有 `pbr_showcase` 有 `--snapshot`。先测**噪声底**：同参 `--freeze-at 1 --snap-at 1.2 --yaw 0.7 --pitch 0.2 --radius 6` 下同引擎两次运行只差 HUD 那行实时 fps（diff bbox (85,11,660,50)、变化像素 **0.0%**）——不加 yaw/pitch/radius 时噪声底是 86.4%，直接拿它当“修复前后”会得出完全相反的结论。换旧引擎（仅 `EnvironmentMap.cpp` 回退到改动前）对照：old ↔ new **98.2% 像素变化**、最大差 214/255、均值 37.09/255（上 1/4 帧 37.9、中段 29.4、下半 40.7）。另三个 demo 没有 `--snapshot` 开关，只能以探针数字记录。
- **不改行为的那半边**：`night_forest` 拿到同一张表后，`--off hud --freeze-at 8 --snap-at 9` 的截图与改动前 **逐字节全等**（`cmp` 通过、diff bbox `None`，末行日志仍是 `5 world draws / 1406 instances, 0 capture faces, env FBO capture`）——它本来就是按规范写的，搬家不改行为；反过来这也是“表上提没把 demo 顶坏”的证据。
- **验证与文档**：全量构建自有 `src/**` 零告警；探针目录删除后重建，`output/` 恰 28 个可执行，逐个 `--quit-after 2` 冒烟 **pass=28 fail=0**。`AGENTS.md`（文件地图给 `src/gldx/texture/` 标注唯一真源、「报错 → 修复」新增一行、「约定」新增“cube 面约定只有一份”、`night_forest` 条目 ⑥）与 `doc/user/10-demos.md`（`night_forest` 叙述里的“同一张面基表”改为引擎那一份）同步。

### 新增 demo `night_forest`：实例化夜景（1400 棵树 5 次 draw）+ 星空 cube + 木箱的六面 FBO 反射/折射；`InstancedMesh` 拿到逐顶点色

- **新增 demo `night_forest`**（`src/demo/night_forest/`：`main.cpp` + `Shaders.h` + `Sky.{h,cpp}` + `Scene.{h,cpp}` + `Passes.{h,cpp}` + `Input.{h,cpp}` + `Hud.{h,cpp}`，12 文件）：一个能飞进去看的夜间场景，主角是 GPU 实例化——两份 `InstancedMesh` 画 1400 棵树（默认 seed 实测 817 冷杉 + 583 阔叶，4850 个候选点因 3.1 m 间距被拒），地面、四盏灯笼和木箱各一次 draw，**整个世界 5 次 draw / 1406 个实例**，末帧固定打印这一行。可执行总数 27→28（demo 26→27）。
- **引擎扩展（本 demo 的“允许扩展某个类”那一半）**：`InstancedMesh::Create` 的几何 VBO 多接两条 divisor 0 的属性——uv 到 location 2、**逐顶点色到 location 9**，`shaders::kInstancedVertex` 相应改成 `vColor = aColor * aVertexColor`。选 9 不选 4 是因为 `Mesh::Upload` 已经用 4 表达同一个属性，两套布局共用一个编号就是一个 program 静默读另一套的垃圾。相乘而不是替换，且 `GeometryFactory` 把 `Vertex::color` 留成白，所以不填它的调用方逐字节不变——这条不是推测而是实测：把三个引擎文件还原到改动前重编 `pbr_showcase`，同参数两帧对比，**第 60 行以下 1600×1200 全等**，差异只剩 HUD 那行实时 fps 文字。一个实例从此可以是多色的（树皮棕 + 针叶绿，否则每个颜色要一份实例数组加一次 draw），而 alpha 通道顺手当**逐顶点的材质许可**：灯笼只有玻璃为 1（自发光）、木箱整面为 1（允许花环境光）、树皮树冠为 0——“谁有资格反射”是顶点说了算，“反射多强”仍是逐次 draw 的 uniform。
- **星空天空盒是 CPU 生成的 6×512² half-float cube**，`--stars PATH` 可换成自备 2:1 全景走同一张面基表重投影（两条路径共用 `SampleMoon`，所以不会就月亮位置各说一套）；仓内不放二进制资源，因此默认程序化。**星点从 gather 改成 splat 是本条目最大的一次返工**：gather 的搜索半径只有一个格点，星点的高斯必须窄于半个 texel 才不被截断，而 512 面的一 texel 在这块 retina 窗上是约 5 px——“窄于半 texel”无论怎么写都是硬边方块，截断还在格点边界铺出整片网格纹；splat 反过来按**真实夹角**把每颗星写回周边 texel，宽度自由、六个面的接缝由“每面各自问自己的 texel 看到什么、半份相加”自然成立。朴素 splat（每 texel 从表里重建三个向量 + `normalize` + `acos`）实测 5.2 s，用面基向量正交性折成闭式标量（`|w|² = 1+s²+t²`、`w·sd = a(1+s·bs+t·bt)`、`chord² = 2(1-cos)` 顶替角度平方省掉 `acos`）后 0.12 s；整片星空 1.7 s、进程启动 8.5 s→2.4 s。银河两层 fBm 只在带内算（阈值 0.02、八度 3/2）：带外的值已低于 half 存得下的尾数，实测 base pass 2.28 s→1.58 s。`Fbm` 因此多一个 `int octaves = 4` 形参。
- **两个只在画面里可见、只在缓冲里可定位的 bug**：（1）`as = a * bt` 笔误（应为 `a * bs`）让 `cd` 远大于 1 ⇒ `chord2` 为负 ⇒ `exp(+…)` 溢出 `inf` ⇒ `ToHalf` 把 inf/NaN 编成黑，表现为天空一块 564×420 px 的纯黑矩形且星点全灭；修法是改回 `a * bs` + `std::max(0.0f, chord2)` 防御，并把“天空纯黑且无星 ⇒ 先扫 rgb 累加缓冲的 `isfinite`，而不是怀疑着色器”写进注释。（2）gnomonic 投影只覆盖金字塔 `|b|,|t| ≤ 1`，掠平面方向的星 `bs` 可达 1e4、`rTex` 可达 3e11，`static_cast<int>` 是 UB 且盒子越界写坏堆——加 `slack = 1 + 4·reach` 提前跳过并 `r = min(n, …)` 夹紧。
- **木箱是“某一时刻随机向一个方向移动”与“四周反射/折射”两件道具的合体**。漫游整个住在一张**由 seed 决定的路径表**里（0.1 s 固定步长、预计算 600 s、`t = 3 s` 起走、出 16 m 半径就转向回家而不是反弹），渲染循环不挑方向，所以 `--freeze-at` 之后箱子位置是时钟的纯函数。环境是六面 RGB16F cube（默认 256 px，near 0.35 让脚下那面不被裁进反射、far 260 让雾先于远平面收距离）；**只有箱子真动过才重抓**，停着时 HUD 打 `faces 0` 且复用上一帧 cube——反射静止与不重绘是同一件事。三处 GL 约定写进注释：③ 写一张图的同时不能采样它（抓那六面 `includeCrate=false`，且 unit 11 暂时指回星空 cube）；④ `samplerCube` 是静态声明而 `uEnvMix` 是运行期值，所以 unit 11 对本 program 的**每次** draw（包括树）都是 active sampler，Apple GL 上它指向不完整的图就是整个 call `INVALID_OPERATION`、驱动丢掉所有三角形，因此无条件绑一张真 cube；⑤ cube 按方向采样没有屏幕导数，必须 `textureLod`。**按需求把 mix 权重压低**：`envMix` 默认 0.18（`[`/`]` 或 `--env-mix` 抬到 0.5–0.6 才做取证对照），反射与折射由同一条 Fresnel 曲线逐像素混合。
- **光照是 Gooch 而不是 PBR**：0.03 量级的月亮加四盏灯笼，物理响应的正确结果是剪影。一份 `kGoochGlsl` 共用车间服务地面/两类树/灯笼/木箱（明暗交界是一条**边**而不是余弦坡，暗部是一个**颜色**而不是零），受光侧偏暖、不受光侧压冷蓝紫，外加只在 terminator 暗侧生效的 `uShadowLift`，于是“灯笼光池是暖的、十米外是冷的”而画面没有一处纯黑。`3` 关点光、`4` 关雾各自少了什么一眼可见。
- **顶替引擎 pass 的代价（踩过，写进 `Passes.cpp` 与 AGENTS.md）**：`LightBuffer::Update()` 只重传字节，不会把块重新绑到 `SetBlockBinding` 的 index 上，所以自己排 pass 的 demo 必须显式 `f.lights->Bind()`——漏掉的症状是“世界纯黑而天空盒正常”，因为 `LightingBlock` 读到全零。
- **文档同步**：`AGENTS.md`（TL;DR 计数 27 demo/28 可执行、成品演示列表加 `night_forest`、文件地图新增 `src/demo/night_forest/` 一节并给 `src/gldx/geometry/` 的 `InstancedMesh` 标注 loc 0/1/2/9 接线）、`doc/user/10-demos.md`（画廊新增 `night_forest` 一节：画面/实例化与逐顶点色/星空 splat 的成本账/Gooch/漫游与抓取/三组取证像素差/键位与 CLI；索引表新增一行）、`doc/user/README.md` 覆盖矩阵（“实例化/光照 UBO 绑定/程序化生成贴图/IBL 天空盒/自定义 RenderPass 链”五行补 `night_forest`，新增“cube FBO 六面抓取 → 反射 + 折射”一行）、`doc/user/3-geometry-scene.md` §4（属性接线表、相乘语义、统一缩放约定、`night_forest` 现场演示链接）。
- **验证**：全量构建零告警（自有 `src/**`）；同参数两次 `--snapshot` 逐字节全等（`--off hud --freeze-at 8 --snap-at 9`）；三组对照的像素差 bbox **恰好落在箱子那一块**（(617,466)–(986,773)）——`--off capture` 最大 95/255（默认帧映出身后灯笼的暖池与树线冷紫，关掉后只剩冷紫底 + 离散星点，即“镜像天空”而不是“镜像森林”）、`--off refract` 最大 39/255、`--env-mix 0.6` ↔ `--env-mix 0` 最大 88/255；`pbr_showcase` 有/无引擎改动除 HUD 文字行外全等（向后兼容的实测）；目测核对默认机位（星点为离散亮点、之间有暗空、银河带隐约、暖灯笼/冷阴影两级成立）与贴脸机位（箱子读出反射）两组画面。

### 文档结构：根 `README.md` 收缩到 30 行，细节迁入 `doc/`

- **根 README 从 303 行压到 30 行**，只保留一句话定位、5 条硬事实（语言与交付面 / 图形面 / 构建 / 产物 / 当前正式版）、4 行快速开始、配置摘要一句、3 行文档导航表和许可与范围。原则写进 `AGENTS.md` 的约定首条：长段落、表格、逐 demo 叙述一律不进 README。
- **内容按职责归位，没有删除任何信息**：新建 [`doc/user/10-demos.md`](doc/user/10-demos.md)（Demo 画廊：最小实现基线叙述、四个成品演示的画面/键位/取证像素差、26 行 demo 索引表、无头取证段）；新建 [`doc/developer/release.md`](doc/developer/release.md)（CI 触发与输入表、矩阵行为、产物命名、三平台差异、`release.sh` 版本锚点表）；目录树并入 `doc/developer/design.md` 新增的 §10「仓库布局」；依赖表、`-DGLDX_ENABLE_ASSIMP=OFF`、`build.sh` 自愈行为与配置摘要并入 `doc/user/1-getting-started.md` §3–§4；共享命令行开关总表并入 `doc/user/2a-window-input-cli.md` 新增的 §8.1。
- **`release.sh` 的版本锚点仍然是硬约束**：它用三条 `sed` 改写 README 里的 `GLFW_Template X.Y.Z configuration:`、`releases/tag/vX.Y.Z` 与 `[vX.Y.Z]`。瘦身后这三处字面串被保留在 README 第 9 与 20 行；锚点只允许存在于 `README.md` 与 `AGENTS.md`，`doc/` 正文（含新写的入门与发布文档）一律用 `<版本>` 占位，避免制造第六处需要同步的地方。
- **顺带修掉的陈旧事实与失效链接**：`doc/user/1-getting-started.md` 的 demo 计数「共 16 个」改为 26；原先指向 README 锚点的三处入链（入门 §5、`2a-window-input-cli.md`、`8-advanced.md` 末段）分别改指 §8.1 / 画廊 / `doc/developer/release.md`；`doc/README.md`、`doc/user/README.md`、`doc/developer/README.md` 的索引与覆盖矩阵补上新文件。
- **验证**：`wc -l README.md` = 30；以 `NEW=9.9.9` 干跑 `release.sh` 的三条 README `sed`，三处锚点全部命中且 bump 后 README 内旧版本号残留为 0；`grep` 全仓确认没有残余指向已删除 README 锚点的链接。

### `glass_water` 的水改成真 PBR（alpha 是推导出来的），并加上透视/正交投影切换

- **`Surface` 的四个手调旋钮换成三个物理量**：删 `fresnelPower`/`reflect`/`specular`/`shininess`（四个旋钮各自为政，同一块玻璃可以既“高光很尖”又“菲涅耳很平”），换成 `ior` + `roughness` + `absorption`/`pathLen`。F0 由 IOR 推导（水 1.333→2.0%、玻璃 1.52→4.0%、肥皂膜 1.4→2.9%），fragment 是一份电介质 Cook-Torrance：`D_GGX` + `V_SmithGGXCorrelated`（把 `1/(4·NoV·NoL)` 折进可见度项，所以刻意没有独立的 G 项）+ 矢量 `F_Schlick(cosT, vec3 f0)`。湖面与玻璃板从此只差四个数，不差一个 program。
- **alpha 不再是“有人选的值”，而是守恒推出来的**：入射光里 F 被反射、`(1-F)·absorb` 被吸收、只剩 `(1-F)·T` 穿透，所以 `coverage = mirror·fresnelToAlpha + (1-mirror)·absorb`，`fresnelToAlpha = 1` 时严格等于 `1-(1-F)T`，两项之和恒为 1。水的 `baseAlpha` 从 0.34 掉到 0.05——那 0.34 里绝大部分本来是在冒充反射和吸收。`fresnelToAlpha < 1` 也从此有了明确语义：这块表面在谎报自己的反射率（磨砂板 0.12、彩色箱 0.4）。
- **Beer-Lambert 斜程吸收：一行换掉一张贴图**。`slant = pathLen / max(NoV, 0.12)`、`trans = exp(-absorption * slant)`，系数按真实水的比例（红先死、蓝最后，0.34/0.085/0.115，尺度取清澈海水的三分之一——是泳池不是大洋）。正看读得出池底格子、斜看是一堵绿墙、远岸总比近处暗，三个现象都是这一行的结果，没有贴图、没有 mask、没有第二个 shader。
- **环境是解析天空，且与穹顶贴图共用同一组常量**：`kSkyZenith/kSkyHorizon/kSkyNadir` 在 `Scene.cpp` 只写一次，`MakeSkyDesc` 拿它涂贴图、shader 拿 `SkyRadiance(dir)` 涂反射，于是“反射”不可能与它声称在反射的那片天空不一致。`PrefilteredSky(R, N, blur) = mix(SkyRadiance(R), SkyRadiance(N), blur)` 是 prefiltered mip 的最廉价替身（两个极限都对），因此也不需要 BRDF integration LUT。地平线刻意**不**调成最亮的一档：水平面正是从正上方取环境光（`SkyRadiance(n)` 对 `n = up` 仍落在地平线带上），乳白地平线会把全场景抬成一片灰，而菲涅耳正是本片要演示的东西、它需要对比对象（第一版 PBR 帧就翻车在这里）。
- **踩到的真坑：PBR 水那片“白沫”是亚像素高光火点**。GGX 在 roughness 0.06 时峰值 ~2.4e4，而波面法线只在**顶点**上采样，三角形内部是平的，MSAA 把这些在样本间乱跳的火点摊成了一整池白雾。修法是 Karis 的解析高光抗锯齿，两步缺一不可：用 `fwidth(n)` 测出三角形内缺失的斜率方差、按平方和展宽 lobe；再按“lobe 比太阳圆盘宽就按两者立体角之比缩放贡献”裁剪峰值（否则表面越粗糙高光反而越亮而不是越铺开）。太阳角半径写成 `kSunAngle`、立体角用 `PI*θ²` 而非 `2*PI*(1-cos θ)`——后者在 float 里是两个七位有效数字相同的数相减。把 roughness 调大蒙混会一并毁掉镜面，也就毁掉要演示的菲涅耳。
- **premultiplied 与 coverage 是配对关系（本轮最严重的一次自我纠正）**：改完第一版整帧过曝、玻璃板成白板。根因是我误以为“shader 输出的已经是物理加权辐射”而删掉了 `uPremultiply`，但 `(ONE, 1-SRC_ALPHA)` 不缩放源色，于是每一层都把**全额**辐射叠到刚被它放行的 `(1-a)` 背景上——五块“10% 玻璃”就刷白一帧。这不是调参问题，是把衰减写成了相加。现在 `premul_` 由 `BlendPass` 按层给：只有混合方程是 `(ONE, 1-SRC_ALPHA)` 的那一层为 1，Sky/Opaque/Cutout/Glow 为 0。顺带把论述改准：Straight `(SRC_ALPHA, …)` 是**同一处算术写在固定功能单元里**，标量 alpha 下两者逐字节相同（实测 `--blend straight` 与默认帧 0 像素差），真会坏的是“错配的一对”——两边都不乘就刷白，两边都乘就是 a² 衰减、最先被抹掉的是远岸镜带。
- **透视/正交切换：`Tab` 换的是 `uViewProj`，不是标签**。`main.cpp` 每帧按 `input.ortho` 重设 `SetPerspective`/`SetOrthographic`（resize、滚轮、Tab 三处都会动它，重设而不是在按键时设一次，才能保证帧末状态就是 HUD 要报的那个），顶点阶段没有任何分支。正交唯一真正需要 shader 知道的是**视线方向**：正交 frustum 里每条光线平行，“眼位到像素的向量”不是粗糙近似而是未定义，硬套透视式会让 NoV→菲涅耳→守恒 alpha 随屏幕位置漂移（边缘最亮），纯属投影伪影。于是 `uOrthographic`/`uCamForward` 透传、`viewDir = -normalize(uCamForward)`；掠射镜带在正交下变均匀不是需要打的 bug，那就是“去掉透视”这件事的含义本身。
- **切换时把取景交过去**：`Tab` 翻转那一帧按 `orthoHeight = 2·d·tan(fov/2)`（d = 相机到水面中心 `(0,0,-14)` 的距离）把透视取景换算成正交盒高度，反向时 fov 保持原值——一个会顺手缩放场景的切换和一个只换标签的切换，看起来都是 bug。滚轮归投影不归飞行：乘法式（×0.9/×1.1）缩放当前生效的那个量，各自夹区间（fov 8..110、盒 2..80，上限来自场景 36×24 的尺寸）。新增 CLI feature `ortho` 与选项 `--ortho-height`，`--fov` 从“只设初值”变成“和滚轮共用同一个活量”。
- **HUD 打印的是从物品表回读的材质**，不是“要求 shader 同意的字幕”：`water ior 1.333 -> F0 2.04% rough 0.06 path 3.2 m` / `absorb 0.340/0.085/0.115 a=1-(1-F)T premul=yes`，改了材质而这一行没变，说明改动根本没上 GPU；`premul` 在混合方程不是 premultiplied 时转琥珀色。投影行也打印真正定义它的那两个数（`fov 55.0 deg` 还是 `box height 12.4 m`），于是 Tab 的取景交接可以直接读出来核对。
- **第三条可复现性前提（本轮新增）**：指针未捕获时**整个输入层都不驱动仿真**——`HandleKeys`/`ReadFlyIntent`/`MouseCallback`/`ScrollCallback` 一律先查 `in.captured`，只留 `F`/`Esc`/`X` 三条逃生键。起因是一次 `--snapshot` 运行差出 36% 像素：脚本化取证的窗口仍然是 frontmost，桌面上一杂散按键就把相机开走了，而 `ScrollCallback` 当时还没有这道闸门。“只在没人碰键盘时可复现”的复现性不叫复现性。
- **四道闸门的像素差全部重测**（默认混合模式已从 straight 改为 premultiplied、材质全换，旧数字作废）。取证帧 `--pos-x 0 --pos-y 3.4 --pos-z 12 --yaw 0.30 --pitch -0.06`，`--off hud --freeze-at 2 --snap-at 3`，判据为“灰度差 > 0.6% 满量程”的像素数（1600×1200 = 1,920,000 px）：`--off sort` 57,429（2.99%）、`--on depthwrite` 24,827（1.29%）、两者同开 29,551（1.54%）、`--off shell` 328,795（17.12%）、`--off cull` 389,302（20.28%）、`--blend additive` 617,657（32.17%）、`--blend straight` **0（逐字节相同）**、`--on ortho` 1,860,700（96.91%）；同参数两次运行 `cmp` 全等。提交计数按闸门自洽：默认 47/79、关排序 12/44、关壳双趟 47/71。
- **一处诚实修正**：`--on depthwrite` 单独打开时，本取证帧里被吃掉的是两盏 additive 灯（Glow 层最后画，而深度测试一直开着），“水面 tile 吃掉水下箱子”则需要 `--off sort` 先让 tile 抢在箱子之前提交——**深度写与排序各管这件事的一半**，旧文档写成单靠 `2` 就能复现是不准确的（正确排序下箱子先于盖它的 tile 提交，先画的东西不会被后来的深度值拒掉）。
- **文档同步**：README（首段与“已实现的图形能力”改写 `glass_water` 一句、目录树注释、CLI 表补 `--on ortho`/`--ortho-height` 并标注 `--blend` 默认值已变、运行效果段重写材质与投影部分并换上新像素差、Demo 索引表一行）、`AGENTS.md`（TL;DR 的 demo 描述、可复现性“两条→三条”并新增输入闸门那条、受害者段补“哪个开关在起作用 ≠ 哪个单独能复现”、文件地图里 `glass_water` 那条的 features+options 清单与关键约定 ⑦（守恒 alpha 与 `uPremultiply` 按层配对、高光火点的解析 AA）/ ⑧（正交下 `viewDir` 取相机前向、每帧重设投影、`Tab` 的取景交接）/ ⑨（默认已是 premultiplied、输入层 `captured` 闸门））、`doc/user/8-advanced.md`（新增 §1.2「alpha 是守恒推出来的」与 §1.3「透视 ↔ 正交」两小节；§1.1 的闸门表补“`2` 单独打开先吃掉的是 additive 灯”的因果修正，并加一段取证纪律 + 重测像素差表）、`doc/user/6-camera-picking.md` §2（正交 frustum 无眼位 ⇒ 片元视线方向未定义，链到 §1.3）、`doc/user/README.md` 覆盖矩阵（新增“电介质 PBR 透明 / 守恒 alpha”与“透视 ↔ 正交切换”两行）。
- **验证**：`d_glass_water` 增量构建零告警；九组 snapshot 运行全部 rc=0（参考帧 + 六道闸门对照 + straight + 正交），stderr 只有预期的 `N blend submissions, M total draws` 一行；同参数两次运行 `cmp` 全等；`--blend straight` 与默认帧逐字节相同（守恒论述的交叉验证）；材质改动不动提交序列（47/79 与 PBR 改造前一致）；目测核对透视（近处读得出池底格子、远岸是均匀镜带）与正交（五块板同尺寸不收敛、镜带均匀）两帧。

### 新增 demo `glass_water`：自由飞行的玻璃/水面场景，把“深度测试吃掉后方像素”拆成四道各自可关的闸门

> 本条目描述的是引入时的形态：透明度还是四个手调旋钮、默认混合方程还是 straight、相机只有透视。三者都已被顶部条目替换，其中的像素差数字（6.51% / 2.21% / 5.22% / 23.04% / 23.29% / 38.30%）与“单靠 `2` 就能复现箱子消失”的说法均已作废，以顶部重测的数字为准；五层状态机、排序粒度、线性 HDR 混合、borrowed label 等与材质模型无关的结论仍然有效。

- **新增 demo `glass_water`**（`src/demo/glass_water/`：`main.cpp` + `Shaders.h` + `Scene.{h,cpp}` + `Input.{h,cpp}` + `BlendPass.{h,cpp}` + `Hud.{h,cpp}`，10 文件）：一个能飞进去看的透明/深度对照场。不透明侧是 36×24 水池的甲板条石、四根立柱、三个破水而出的桥墩、两颗水底礁石；cutout 侧是远岸栅栏与两面格栅屏；透明侧是一张切成 6×6 的水面（`baseAlpha 0.34` + Fresnel 抬到 0.50，正看能透水、掠射几乎成镜）、**五块只有 `baseAlpha` 不同的玻璃板**（0.10/0.20/0.30/0.50/0.80，同一物件的透明度梯子）、一只水下彩色箱子（0.62）、一个 `baseAlpha 0.04` 的肥皂泡（全靠 Fresnel 才看得见）、一块 `baseAlpha 0.72` 的磨砂板，以及三盏 additive 灯。可执行总数 26→27（demo 25→26）。
- **`BlendPass` 不用 `BuildPbrPipeline()`，自己排五层状态机**：`Sky`（`GL_DEPTH_TEST`/`GL_DEPTH_WRITEMASK` 全关 + `glCullFace(GL_FRONT)`，否则一个 90 单位的穹壳自己就把深度缓冲写满）→ `Opaque`（写深度、关混合）→ `Cutout`（`discard`：既不写色也不写深度，属不透明侧，无需排序）→ `Blend`（开混合 + `glDepthMask(GL_FALSE)` + 远→近）→ `Glow`（additive，顺序无关，画末尾）；链为 `BlendPass → PostProcessPass → GlassHudPass`。一份 GLSL 410 服务五层，透明度全由 uniform 参数化（`baseAlpha`/`fresnelToAlpha`/`coreToAlpha`/`alphaCutoff`/`iridescence`/`emissive`），因为“五层”是**状态机差异**而不是着色器差异。
- **四道闸门各自一个键、一个 `--off` 名**：`1` 排序、`2` blend 层写深度、`3` 闭合壳双趟、`4` 混合方程（straight/premultiplied/additive），外加诊断 `C` 剔除、`V` 线框、`B` Bloom、`H` HUD、`F` 指针。默认配置就是正确配置，所以 `--off` 的名字就是“此刻被拿掉的那个保证”，不设 `--off` 的那次运行就是参考帧。
- **关键纠正（写进注释与文档）：受害者不可能是任何不透明物体**。不透明层先画且写深度，透明物在它之后通过深度测试，“玻璃把石柱吃掉”在正确层序下压根不会发生；会被吃掉的只有 **blend 层内部的兄弟图元**——盖住水下箱子的那片水面 tile 只比箱子先提交并且写了深度，整只箱子就没了。因此箱子从“玻璃板后面”迁到开阔水面下（放在板后会被五层衰减到看不见，而看不见的伪证什么都证明不了），旁边几米外那只不透明桥墩是对照组。
- **排序粒度 = 同一个开关的另一半**：`MakeWaterGrid` 按 tile 逐块发索引（顶点仍共用一张 `vertsX×vertsZ` 网），得到 36 个索引连续的 `GeometryRange`，与物体塞同一张排序表；否则“排序已开”仍会在一个跨几米的大 quad 内部错序。副产品是免费的对照实验：`Mesh::Draw()` 按声明序遍历 `ranges_`，关排序时走它就能拿到**同一批三角形的错误顺序**，不需要第二份几何。
- **混合发生在线性 HDR target 里**：8 位整数会把每个中间值舍入并把 additive 的灯截顶（`1 + 1` 不再是 2），编码留给 `PostProcessPass` 的 exposure + ACES，所以本 pass **不**自己 `pow(1/2.2)`（与 `textured_sphere` 的直渲窗口正好相反，区别在链上有没有后期）；`glBlendFuncSeparate` 的 alpha 通道用 `GL_ZERO, GL_ONE` 钉住目标 alpha，否则会被逐层抹平。
- **HUD 只打印回读到的东西**：`glGetIntegerv` 取 `GL_DEPTH_TEST`/`GL_DEPTH_WRITEMASK`/`GL_BLEND`/`GL_CULL_FACE`/`GL_BLEND_SRC_RGB`/`GL_BLEND_DST_RGB` 而非“它以为自己设了什么”，并列出真实提交序列（`drawn far->near (44 submissions): 41.9 m water sheet tile 0 … 39.0 m frosted slab`）——测错对象是这类面板最常见的失效方式。`Execute` 末尾显式恢复 GL 默认状态（深度写/混合/剔除），不依赖下一个 pass 自己设。
- **取证时发现并修正了两条可复现性前提**（已回写进 `AGENTS.md` 与 demo 头注释）：`--freeze-at SEC` 必须**不晚于** `--snap-at`（波时钟停在 freeze 时刻，晚于它的快照仍拍到在动的海面，首次 sweep 因此差出 6470 像素），且比较必须 `--off hud`（HUD 有实时 fps，留着它等于每次比一遍文字）。两条都满足后同参数两次运行 `cmp` 全等（diff = 0），像素差才能当测量：相对正确帧 `--off sort` 6.51%、`--on depthwrite` 2.21%、两者同时（“被吃掉”帧）5.22%、`--off shell` 23.04%、`--off cull` 23.29%、`--blend additive` 38.30%；裁切放大核对确认绿水下箱在正确帧清晰、在“被吃掉”帧几乎整块消失。
- **踩到并修掉的库级细节**：`Scene::Add` 返回 `items_` 里的 `Item&` 而 pass 长期持有，超出 `reserve` 就静默悬垂 ⇒ 加 capacity 检查并打 `stderr`；`Item::label` 是 borrowed `const char*`，带数字的标签必须用 `static const char* const[]` 而不是临时缓冲；非均匀缩放（玻璃板是 2.6×3.2×0.06 的压扁立方）下 `mat3(model) * n` 会把法向扭离曲面，而场景静止 ⇒ 逆变换矩阵在 `Build()` 里算一次。
- **已知且刻意保留的伪影**：`Texture2D::Upload` 总是生成完整 mip 链，每级都把木条与孔洞平均，所以远处的 cutout 栅栏会往不透明方向淡出（要修得做 coverage-aware mip 或 alpha-erode 通道，那是另一个课题，遮住它反而把课上了）。同样保留：`Glow` 层“画最后”只在灯都是最近透明物时合法，一旦某个 glow 应在透明面之后就必须回到 Blend 层参加排序。
- **文档同步**：README（首段亮点/产物计数 25→26/“已实现的图形能力”新增分层透明渲染/目录树/运行效果新增三段/Demo 索引表新增一行/CLI 表补透明功能名与 `--pos-*`、`--blend`、`--wave/--speed/--fov`）、`AGENTS.md`（TL;DR 计数 26 demo/27 可执行、文件地图登记新 demo、“验证一个渲染开关是否真的还生效”一节补上 `--freeze-at ≤ --snap-at` 与 `--off hud` 两条前提，并记下“受害者必须本身可见”这条取证陷阱）、`doc/user/8-advanced.md`（新增 §1.1 “透明层：一个 pass 里的四道闸门”，含闸门表 + 三条“API 从不报错”的坑 + additive 免排序的边界，并把 glass_water 加进 §1 现场演示列表）、`doc/user/README.md` 覆盖矩阵（新增“透明层序/深度写入/排序粒度/混合方程”与“cutout 与透明的分界”两行）。
- **验证**：全量构建零告警（自有 `src/**`）；27 个可执行 `--quit-after 2` 回归 pass=26/fail=1（唯一 fail 是 `shader_stages` 的 macOS 驱动 `FALLBACK … SW vertex processing` 提示，仓内已记录为良性且与本次改动无关）；十组 snapshot 运行全部 rc=0、应用自身 `stderr` 无错（七组闸门对照 + 两组重复运行）；另有水下（`--pos-y -1.2`）与贴脸玻璃栏两组视角变体目测正常；同参数两次运行 `cmp` 全等；11 组对抗 argv（`--blend nonsense`、`--wave inf`、`--pos-x nan`、`--speed 1e300`、`--snap-at -5`、`--fov 0`、`--freeze-at nan`、`--yaw 1e300`、孤参数 `--blend`、`--off nonsense`、`--pos-y 1e300`）全 rc=0 且只打出预期的 unknown blend / unknown flag 提示行，无 UB、无 NaN 进入 uniform；计数自洽：44 = 36 tile + 8 个 blend 物体，47 = +3 盏灯，79 = 1 天空 + 14 不透明 + 9 cutout + 44 + 8 次壳第二趟 + 3 灯（关排序时水面归为 1 次提交 ⇒ 12 submissions / 44 draws）。

### 修掉 `GeometryFactory::Sphere` 的绕序，并给 `textured_sphere` 接上真正的 TCS/TES 细分

- **`GeometryFactory::Sphere` 的索引一直是 inside-out 的（库级 bug，非 demo 问题）**：旧索引序 `{i0, i1, i0+1, i1, i1+1, i0+1}` 让每个三角形的右手法向指向**球心**，而 `Renderer::Init()` 设的是 `glFrontFace(GL_CCW) + glCullFace(GL_BACK)`，于是从外侧看整个球皮都是背面。用 `segments=4, rings=2` 的具体顶点复核：三角形 `(5,10,6)` = `((1,0,0),(0,-1,0),(0,0,1))` 的 `cross(v1-v0, v2-v0) = (-1,1,-1)`，与该处外法向 `(1,-1,1)` 正好反号。因为全仓引擎着色器**没有一处**用 `gl_FrontFacing` 做双面翻转，也没有任何 GL 报错，结果就是 10 个引用 `Sphere` 的 demo（`pbr_showcase`/`pbr_lighting`/`instancing`/`geometry_upload`/`ibl_environment`/`shadow_csm`/`postprocess_bloom`/`multi_viewport`/`multi_window_levels`/`camera_picking`）一直在画“远侧球皮的内表面”。**上一轮把画面发闷发暗完全归因于缺 sRGB 编码，那个结论只对了一半**：sRGB 是真的，但绕序才是量级更大的那一个原因，本 CHANGELOG 与下游文档都已改为并列两因。
- **修复 = 每个三角形反序**（`{i0, i0+1, i1, i1, i0+1, i1+1}`），并在 `GeometryFactory.h` 的文件级注释里把约定写成一句话：*本文件的工厂都按“从顶点法向所指那一侧看为 CCW”缠绕*，与 `Renderer::Init()` 的期望一致。顺带纠正 `Plane` 里那句把 CCW 误写成 CW 的注释（几何本身没变，索引 `{0,2,1, 0,3,2}` 的两个三角形右手法向确实是 `+y`）。
- **决定性 before/after 取证**：备份后把索引序改回旧值、只重编 `pbr_showcase`、`--snapshot` 出图，再还原重编出对照图——旧序下球阵里每个球都是一只**开口的碗**（近侧皮整个被剔掉，看见的是远侧内壁），新序下是实心着色球。截图在 `/tmp/pbr_before.png` / `/tmp/pbr_after.png`，尺寸差 ~48 KB。
- **`Mesh::DrawAs(GLenum)`（新 API）**：把索引流按 `glPatchParameteri(GL_PATCH_VERTICES)` 的分组交给细分阶段，存在的唯一理由就是 `GL_PATCHES`——其余模式都已有专属归属（实例化 → `InstancedMesh`，GPU 决定数量 → `VertexArray::DrawTransformFeedback`），所以只开一个参数而不是给每个模式配一个方法。刻意不遍历 `ranges_`：patch 网格永远是一个整体，中途截断会在非 patch 边界切开索引流。全仓 `glDraw*` 仍只出现在 `VertexArray.cpp`。
- **`textured_sphere` 加第二条细分通路（这才是“顶点细分控制”的硬件那一半）**：上一轮只有 CPU 侧重网格（改 `segments`/`rings`），本轮补上 TCS/TES。三段新 GLSL 410——patch 版顶点阶段把对象空间/世界空间/法向/uv 交给 TCS 并写占位 `gl_Position`；`layout(vertices = 3) out` 的控制阶段把三条外边投影到屏幕、按像素长度算 level（`gl_TessLevelOuter[i]` 是顶点 i 的**对边**，故配对要跨顶点算；自适应时 level 只由边的两端点对称地决定，两个邻居才算出同一个值，否则 T-junction 裂开）；`layout(triangles, equal_spacing, ccw) in` 的求值阶段用 `gl_TessCoord` 重心插值得到弦上点后 `normalize(p) * uRadius` **重投影回球面**，法向直接用重投影方向。关键点是**同一份 MeshData、同一个 VBO/EBO**：球的索引流本来就是每 3 个索引一个三角形，所以 `mesh_.Draw()` 与 `mesh_.DrawAs(GL_PATCHES)` 之间零额外几何代码，`G` 键一键切换两条通路做诚实对照。`GL_MAX_TESS_GEN_LEVEL` 启动时读一次，CPU 侧夹到 `min(cap, 24)` 传给 TCS（超出驱动承诺是 UB 而非静默丢弃）；patch 程序链接失败只 `fprintf` 一条并把 `tess` 关掉，降级到 CPU 网格而不是画空。
- **新交互面**：`G` 切 GPU 细分、`1`–`9` 直接设 level、`A` 切屏幕空间自适应、`C` 切背面剔除（关掉后 fragment 用 `gl_FrontFacing` 压暗远侧皮，这正是**定位绕序问题的方法本身**）。CLI 从 1 个 feature 扩到 5 个（`wireframe`/`hud`/`tess`/`adaptive`/`cull`）、选项从 9 个扩到 10 个（新增 `--tess-level`）；顺手把 `segments`/`rings` 的取值从 `static_cast<int>(flags.number(...))` 换成 `flags.integer(...)`——前者遇到 `inf`/`1e300` 是 UB。HUD 升到三行，同屏打印 `verts/idx`、当前通路、`~N tris from M patches`，让“粗笼 + 硬件细分”与“密网格”的代价差异是读出来的数。
- **取证**：`--orbit 7` 下 12×6 笼关掉细分轮廓是**多边形**（`verts 91 idx 432`，144 三角形），开 level 3 后同一份 91 顶点变成**真圆轮廓**（`~1296 tris from 144 patches`）——TES 重投影的直接证据；自适应 + wireframe 图可见“朝镜一侧密、轮廓侧疏”的密度梯度且无破口；`--off cull` 图近侧亮远侧暗，与修复前的明暗分布正好相反。
- **文档同步**：`AGENTS.md`（“加几何”how-to 补绕序自查、“报错 → 修复”表新增“球体画成开口的碗/近侧消失”一行、文件地图登记 TCS/TES 通路）、README（首段亮点/目录树/运行效果/Demo 索引表四处补上硬件细分）、`doc/user/3-geometry-scene.md`（绕序约定 + 同一索引流可当 patch 用）、`doc/user/5-lighting-ubo.md` §3（把“发暗 = sRGB”改为两因并列并给出鉴别顺序）、`doc/user/README.md` 特性表（新增“硬件细分 TCS/TES”行）。
- **验证**：全量 110 目标构建绿；`touch` 三个改动文件后 36 目标重编 `grep -icE 'warning|error'` = 0；26 个可执行 `--quit-after 3` 回归 pass=26/fail=0；`textured_sphere` 六组 snapshot 全部 rc=0 且 stderr 0 行；同参数两次 `--snapshot` sha256 全等（`5163be7c…18c9`），before/after 实验后 `git diff --stat` 确认库文件已还原为修复版。

### 新增 demo `textured_sphere`：细分实时可调的贴图球体，贴图全部程序化生成

> 本条目只到 CPU 侧重网格为止；硬件细分（TCS/TES）与绕序修复在顶部条目，两者共同构成该 demo 的最终形态。

- **新增 demo `textured_sphere`**（`src/demo/textured_sphere/main.cpp`，单文件）：把“细分”做成看得见也量得出的东西。`GeometryFactory::Sphere(radius, segments, rings)` 的两个整数**就是**经线条数与纬线圈数，所以细分控制不需要新 API：`[`·`]`（或 `←`·`→`）改 segments、`-`·`+`（或 `↑`·`↓`）改 rings，钳制到 4..256 / 2..128；HUD 同屏打印换算出的 `verts`/`idx`，让“更平滑”的代价是一个数而不是一种感觉。输入回调只置 `view.dirty`，重建发生在下一帧的 `Execute`（上下文已当前、紧邻要用它的那次 draw）。可执行总数 25→26（demo 24→25）。
- **重网格走 `Mesh::Update` 而不是销毁重建**：整缓冲 orphan 重传、VAO 与其属性接线保留，这是“逐次按键都能实时生效”便宜得起的原因（`GeometryFactory` 的 Stage A 就在渲染线程做，几千顶点量级；demo 要演示的是交互闭环而不是线程外生成）。
- **三张 512² equirectangular 贴图全部在代码里生成，零外部资源文件**（因此三平台无需携带素材、也不引入授权问题）：UV 网格图（u 红→绿、v 加蓝、每 10% 一条十分度线——UV 球的纹理坐标就是 `s/segments`、`r/rings`，所以这张图是“球面参数化”最诚实的可视化：经线必然对齐 segment 列，而每一根极点行无论网格多密都塌成同两个三角形）、带 `[0,0.5]²` 象限标记的彩色 checker（标出 uv 原点与缠绕方向）、以及用 `gldx::Noise(20260922).Fbm3` **沿圆周采样**（`cos/sin` 代替 `u` 线性缩放，因此经度方向无缝，没有朴素噪声图在球后留下那道竖缝）的噪声 planet，固定 seed ⇒ 两次运行逐像素相同。
- **手写 GLSL 410 一对，并完整做了 sRGB 往返**：只读 `gldx::Vertex` 固定布局的 location 0/1/2（position/normal/uv），一个 half-lambert 项保证贴图读得清、一个薄 Blinn 高光让球读得出是曲面，刻意不走 `GeometryPass`/PBR。贴图按 `srgb = true` 上传 ⇒ 采样得到线性辐射，而 glfw 未请求 `GLFW_SRGB_CAPABLE` 的默认帧缓冲不做编码，故写 `FragColor` 前补上 `pow(c, vec3(1.0 / 2.2))`。这一步是本轮真找到并修掉的坑之一（**注意：同批画面发闷发暗还有另一个更大的原因——`GeometryFactory::Sphere` 的绕序，见顶部条目，两因独立、症状叠加，鉴别顺序是把背面剔除关掉看近侧皮是否还在**）：缺它时颜色值全写对了、画面却整体发闷发暗，很容易误去改贴图色板或提亮度而越埋越深（走 `PostProcessChain` 的链已由 ACES + gamma 收尾，所以只有绕过它的 pass 需要自己编码）。
- **无头取证面**：`--snapshot PATH [--snap-at SEC]`（`Window::CaptureScreenshot` 后自动关窗）+ `--quit-after`，初值由 `--segments/--rings/--texture uv|checker|planet/--sphere-radius/--yaw/--pitch/--orbit` 与 `--on wireframe` 给定；`SpherePass::ok()` 让着色器没链接时 main 以非零码退出，而不是开一个静默空窗。
- **文档同步**：README（首段亮点列表/产物计数/目录树/运行效果新增一段/Demo 索引表新增一行）、`AGENTS.md`（TL;DR 计数、文件地图登记新 demo、“加几何”how-to 补上交互式重网格惯例、“报错 → 修复”表新增三行：brew 升级 llvm 后旧构建目录的 `clang-scan-deps` 路径失效、sRGB 往返缺编码导致的“无报错但发暗”（**该行的归因后来被证为不完整，绕序是另一个更大的原因，见顶部条目**）、GLSL 410 函数体内 `const` 初始化不过）、`doc/user/3-geometry-scene.md`（`Sphere` 的两个参数即细分 + 顶点/索引数公式，`Update` 的第二条现场演示）、`doc/user/5-lighting-ubo.md` §3（新增直渲 pass 的 sRGB 往返一段与两条现场演示）、`doc/user/README.md` 特性表（网格上传行补 `textured_sphere`，新增“程序化生成贴图 / 直渲 pass 的 sRGB 往返”行）。
- **验证**：全量重编零告警（自有 `src/**`；`touch` 后重编 `textured_sphere` TU，`grep -iE 'warning|error'` 为空）；26 个可执行 `--quit-after 3` 回归 pass=26/fail=0（`shader_stages` 的 SW vertex processing 为仓内已记录的良性驱动提示）；`textured_sphere --quit-after 3` rc=0 且 stderr 0 行；`--help` 正确列出 `features: wireframe,hud` 与九个选项（后续轮扩到五个 feature / 十个选项，见顶部条目）；同参数两次 `--snapshot` 产物 sha256 全等（画面是时钟与参数的纯函数，像素回归可用）；HUD 打印的缓冲尺寸在四组档位上均等于 `(segments+1)*(rings+1)` / `segments*rings*6`：64×32→2145/12288、96×48→4753/27648、24×12→325/1728、10×5→66/300；截图目测确认三张贴图与两种极端细分均正确（密档轮廓平滑、10×5 呈明显多面体、wireframe 下极点三角扇与 checker 红色象限标记可读）。
- **已知边界（未改，取舍留给使用方）**：换贴图是 `Texture2D::Upload` 的整体重传（其内部先 `glDeleteTextures` 再重建），本 demo 尺寸下无所谓，但真要多张常驻贴图就该走 `AssetManager` 而不是反复 `Upload`；极点三角扇是 UV 球的固有代价（加密只改善中纬度、极点那两行永远塌着），要均匀细分得换球面投影而不是调 `segments`。

### 新增 `gldx::TransformFeedback` + demo `menger_sponge`：几何在着色阶段生成，细分层级是 uniform 而非重建

- **`src/gldx/core/TransformFeedback.{h,cpp}`（新）**：TF 捕获会话的 RAII 包装（`Bind()` / `Begin(GL_POINTS)` / `End()`，move-only，一个 GL id 一个 owner；错线程即 `AssertRenderThread` abort，析构补上未闭合的 `End` 而不是让 GL 状态逃逸到下一个持有者）。计数在创建会话时一并申请 query，使用者不必自己管 query 对象生命周期；读出分两个入口——非阻塞的 `PrimitivesAvailable()` 与取值的 `PrimitivesGenerated()`，热路径只许用前者。
- **`VertexArray::DrawTransformFeedback(mode, tf)`**：顶点数直接取 `tf` 那次会话记录的 `PRIMITIVES_GENERATED`，渲染路径上不发生任何 readback，CPU 从不持有“这一帧有多少几何”这个数；仍守住全仓 `glDraw*` 只出现在 `VertexArray.cpp` 的约定。
- **`ShaderProgram::CreateFromSources` 二参重载 + `TransformFeedbackDesc`**：`layout(xfb_buffer)` 是 GLSL 4.30，OpenGL 4.1 core 基线（macOS 上限）内不可用，故捕获目标的变体名表只能在链接前由 C++ 声明（`varyings` + `bufferMode`，默认 `GL_INTERLEAVED_ATTRIBS`）。单参版行为逐字不变，属纯 opt-in 扩展，不触碰既有调用点。
- **新增 demo `menger_sponge`**（`src/demo/menger_sponge/`：`main.cpp` + `MengerShaders.h`）：门格海绵 level-L 恰有 20^L 个等大轴对齐子立方体（3×3×3 中坐标分量=1 的个数≥2 的 7 格被挖），于是“第几个块”就是一个 20 进制数——`gl_VertexID` 逐位解码出中心，几何阶段把中心展成 24 顶点立方体，`uniform int uLevel` **就是**解码循环的上界：调层级不重建任何东西，CPU 每帧只上传一个循环次数，全仓零顶点缓冲、零属性、零 `Mesh`。默认臂把 LOD 决策交给 GPU：CPU 只上传一个种子立方体，一串 TF pass 读同一个队列、当场画掉投影小于 `--minpx` 的块、只把还要细分的 20 个子块写回下一个 buffer（buffer 里因此只有活工作）；LOD 判据（含队列预算）单点住在顶点阶段的 `vKeep`，画臂与捕获臂读同一个 verdict 并共用穷举臂的几何阶段，所以一个块要么被画要么被分，不会两边都不管而留下洞。几何阶段再做三层剔除：视锥保守包围、亚像素、凸体背面。可执行总数 24→25。
- **文档同步**：`doc/user/8-advanced.md` §5 着色阶段的“现场演示”补第 ④ 条（指向 demo，并说明捕获目标为何必须 C++ 侧声明）；README（首段/产物计数/目录树/Demo 索引表）与 `AGENTS.md`（TL;DR 与文件地图登记新 demo、常见任务新增“把几何队列放在 GPU 上”一条）同步。
- **验证**：全量重编零告警（自有 `src/**`）；25 个可执行 `--quit-after 3` 回归 pass=25/fail=0（`shader_stages` 的 SW vertex processing 为仓内已记录的良性驱动提示）；`menger_sponge --quit-after 4` rc=0、stderr 干净，退出行报 `level 3, 8000 cubes in the closing draw, queue peaked at 400 of 26214`；`GLDX_SNAPSHOT`/`GLDX_SNAPSHOT_AT=2.0` 回读一帧为 1600×1200 framebuffer、非 clear 像素覆盖 40.47%，且该比例在 level 1..5 恒定（外皮未被队列预算啃穿）；`--off cull` 与开启态逐像素 0 差异（剔除只省工作、不改画面）；level 3 两臂在 `--minpx 0` 下差 15/1.92M 像素且全是孤立单像素在三色间翻转（两条中心计算路径的末位浮点差，非缺子树）；立方体数随 level 单调 1/20/400/8000/160000/291240；level 5 默认臂 min 24.2ms 画 436678 个立方体，穷举臂同档 min 195ms 画 302892 个（多 44% 几何、快 8.1×）；13 个畸形 argv 用例（`inf`/`nan`/`1e300`/越界/错功能名）全 rc=0、无 UB、无 NaN 进入 uniform。
- **已知边界（未改，取舍留给使用方）**：`--minpx 6` 下 level 6/7/8 与 level 5 逐像素相同——队列在第 5 个 pass 抽干，`uLevel` 高于此只是名义值，HUD 以 `FULL` 明示截断。解除需把队列 buffer 从 8 MiB/个提到 64 MiB/个，等于把“诚实的降级”换成“沉默的显存账单”。

### 基线演示分层：`src/main.cpp` 改走高层 `Mesh`，手搭底层版下放为 demo `hello_triangle`

- **`src/main.cpp`（目标 `GLFW_Template`）改用 `gldx::Mesh` 画 hello-triangle**：默认最小演示应展示绝大多数使用者该走的高层路径——只填 CPU 侧 `MeshData`（3 个 `Vertex`，position+color），`Upload` 一次、逐帧 `Draw`，不再命名 `VertexArray`/`GLBuffer`/`AttachAttribute`。着色器按 `Vertex.h` 固定布局读 location 0（aPos vec3）与 4（aColor vec4），画面与之前逐像素一致。顺带按仓内约定把 std/GLM 文本 include 移到 `import gldx;` 之前（原文件在 import 之后续 `<cstdio>/<memory>/<span>`，是 MSVC 重定义反模式的幸存者而非例外）。
- **新增 demo `hello_triangle`**（`src/demo/hello_triangle/main.cpp`）：原 `src/main.cpp` 的手搭版本（`GLBuffer::Create` + `Bind` 作用域内逐属性 `AttachAttribute` + `DrawArrays`）原样迁入，作为“愿意关注底层的用户自己来看”的对照实现，两份源码 diff 即是 `Mesh::Upload` 代劳的全部内容；窗口标题改为「manual VAO/VBO」与主目标区分。demo 由 `add_gldx_demo` 的 GLOB 自动收编，免改 CMake；可执行总数 23→24。
- **文档同步**：README（首段/产物/目录树/运行效果/Demo 索引表新增 `hello_triangle` 行）与 `AGENTS.md`（TL;DR/命令注释/文件地图）改写基线描述，并顺手把已过时的 demo 计数（16）修正为实际值。
- **验证**：全量重编零告警；`GLFW_Template` 与 `hello_triangle` `--quit-after 3` 均 rc=0，同一三角形画面。

## v1.5.0

### 库线程安全审计 + 纹理格式映射表去重

- **线程安全审计（结论：无需改动）**：复核单渲染线程模型的落地——`RenderContext` 用 `thread_local bool` 实现线程亲和，仅 `MarkAsRenderThread()` 所在线程为真，所有碰 GL 的成员（构造/上传/绑定/绘制/析构/`Use`）入口都以 `AssertRenderThread(...)` fail-fast 守卫；全库跨线程面仅 `ThreadPool` 与 `AssetManager` 两处且都正确加锁（`queueMutex_` 守提交/待传队列、`storeMutex_` 读写锁护资源表、futures 作唯一交接介质，`Upload` 一律回渲染线程 `ProcessUploads` 执行）。无游离可变全局/单例。
- **纹理格式表去重**：`Texture2D` 的 `DataFormat`/`InternalFormat` 与 `Texture2DArray` 的 `ArrayDataFormat`/`ArrayInternalFormat` 是逐字相同的两张通道→GL 格式映射表（array 版原注释即自陈“Mirrors Texture2D's table”），存在漂移隐患。抽为共享内部头 `src/gldx/texture/TextureFormat.h`（`gldx::detail::` 内 `inline`，纯 `GLenum` 算术、无状态无 GL 调用），两个 `.cpp` 从 global module fragment 引用。净删约 40 行重复，行为完全等价。
- **审慎评估后不动**：`ShaderProgram::Set` 热路径的字符串 hash（名多走 SSO、改动仅省栈上临时对象，ROI 极低且触碰导出 API）、RAII 类的 move/析构样板与 `Bind` 的 `glActiveTexture`（target 枚举各异，强行基类化/参数化即项目警告的透传包装反模式）。
- **验证**：全量重建零告警（模块扫描器只重编纹理 2 个 TU 并重链 `libgldx.a`）；23 个可执行 `--quit-after 3` 回归 pass=23/fail=0（`voxel_terrain` 覆盖 `Texture2DArray`、`model_loading`/`pbr_showcase`/`texture_samplers` 覆盖 `Texture2D` 新路径）。

### 跨平台 CI 修复（v1.4.0 之后累积提交首次过三平台）

- **Linux 链接修复**：`gldxwin` 的 `Window.cpp` 跨静态库引用引擎侧 GMF hook `gldx::EncodeScreenshot`，但各可执行的 `target_link_libraries` 按 `gldx gldxwin gldxcli` 排序——GNU ld 单趟扫描下扫到 `gldxwin` 时 `gldx.a` 已过、无法回头解析，报 `undefined reference`（Apple ld 多趟扫描故 macOS 侥幸通过）。把提供方 `gldx` 移到链接行**末位**（`gldxwin gldxcli gldx`）：gldx 是引擎底层、不反向依赖 gldxwin/gldxcli，且 MSVC/macOS 对静态库顺序不敏感，故改动仅修 Linux、他平台无副作用。
- **Windows 编译修复**：`multi_viewport`/`multi_window_levels` 的 `View.cpp` 直接文本 `#include <glm/gtc/quaternion.hpp>` 并使用 `glm::quat`/`angleAxis`，与 `import gldx` 经 GMF 附到 global module 的 `glm::qua` 在 MSVC 下重定义（`C2953 'glm::qua' already defined`）。改为不再在 demo TU 命名 `glm::quat`：赋值旋转走引擎已导出的 `gldx::Transform::SetAxisAngle(axis, radians)`，island 线框的顶点旋转改用 quaternion-free 的 `glm::mat3(glm::rotate(...))`（`matrix_transform.hpp` 其余 demo 均在 Windows 正常编译）。
- **Windows 编译修复（第二轮）**：`texture_samplers/SamplerPass.cpp` 把 `import gldx;` 放在 `<span>`/`<glm/glm.hpp>` 等文本 include **之前**，而 gldx 的 GMF 已把 `std::dynamic_extent`、`glm::qualifier` 附到 global module，MSVC 对"import 后再文本包含同名 global-module 实体"报重定义风暴（`C2374/C2011/C2953`）。按仓内既有约定（`voxel_terrain/main.cpp`、各 `View.h` 都是 std/GLM include 先于 `import`）把 `<cstdint>/<cstdio>/<span>/<glm/glm.hpp>` 全部移到 `import gldx;` 之前；已扫描确认无其它 demo TU 残留此反模式。
- **Windows 链接修复（第二轮）**：`pbr_showcase/main.cpp` 是唯一直接调自由函数 `gldx::CaptureScreenshot`（module-gldx purview）的 demo，跨静态库时 MSVC 模块链接器不解析该 `::<!gldx>` 修饰的外部符号（`LNK2019/LNK1120`，此前被 SamplerPass 编译失败掩盖；macOS/Linux ld 容忍）。改用其余所有 demo 已在用的 gldxwin 成员 `info.window->CaptureScreenshot`（单窗语义等价）。
- **验证**：macOS 本机重配+全量重编零告警，`multi_viewport`/`multi_window_levels`/`GLFW_Template`/`texture_samplers` `--quit-after 3` 均 rc=0；Linux/Windows 侧改动由 draft CI 复验。

### 清理 `src/assets/shaders/`：镜像废除、demo 自带着色器就近归位

- **背景**：`src/assets/shaders/` 顶层的 8 个 `.glsl` 长期作为内嵌 GLSL 的“可浏览镜像”，但镜像与单一真源（`src/gldx/shader/*Shaders.h` 的 `gldx::shaders::k*` raw string）极易漂移，维护成本高且从不被编译/加载；而真正**从磁盘加载**的 `file_demo/` 着色器混在镜像目录里，语义不亲。
- **顶层镜像废除**：`pbr/depth/skybox/instanced/postprocess/ibl/sprite/debug.glsl` 内容清空，每个只保留三行 `[MIRROR DEPRECATED]` 注释，指名其唯一真源的具体头文件与常量名（不再与头文件同步）。
- **demo 着色器就近归位**：`git mv` `file_demo/triangle.{vert,frag}` → `src/demo/shader_file/assets/shaders/`，`file_demo/{points.vert,squares.geom,points.frag}` → `src/demo/geometry_shader_file/assets/shaders/`，删除已空的 `file_demo/` 目录。因这些路径只由 demo 的 `--vert/--geom/--frag` 命令行传入（无硬编码默认路径、不被 CMake 引用），搬迁零运行影响，`*.vert/.geom/.frag` 也不会被 demo 的 `GLOB_RECURSE *.cpp` 误当源码。
- **文档**：重写 `src/assets/shaders/README.md`（镜像表→真源映射 + demo 新位置）与 `src/assets/README.md` 相关描述；同步 `AGENTS.md`、`doc/agents/author-program.md` §6、`doc/user/8-advanced.md` §3/§5、`doc/user/9-troubleshooting.md` §5、`doc/developer/README.md` 中对镜像与 `file_demo` 旧路径的引用。
- **验证**：全量重建零告警零错误；`shader_file`/`geometry_shader_file` 两 demo 传新路径端到端仍 exit 0（内嵌 fallback 与文件加载两条路径都未受影响）。

### 新增 `multi_window_levels` demo（多窗口的同步↔异步、per-window 剔除、LOD 分档、独立 context）

- **背景**：`multi_viewport`/`render_passes` 只覆盖了多窗口的**同步、同场景、同等级**一角——所有窗读同一个原子时钟、渲染同一份确定性场景、只差一个固定相机偏移。但引擎的分层允许窗口彼此更不同，使用者文档旧 §7 也只讲了这一角，没把“同步↔异步、不同 culling（有些窗显示有些窗不）、不同视角、完全无关的 GL 上下文、窗口的不同等级”这些正交维度摊开。
- **新增 demo `multi_window_levels`**（`src/demo/multi_window_levels/`，`--windows N` 默认 5）：五个“等级”窗，每窗一个 `Profile`（`Profiles.{h,cpp}`）同时沿四个独立轴取值——**时钟**（Sync 读 `SharedState` 原子相位 vs Async 用 `FrameInfo::dt` 各自累积，带不同 `rate`）、**视角**（固定 yaw/pitch/radius，绕到对面的 `rear-guard` 与 `flagship` 共享同相位却剔成不同可见集）、**视距/FOV**（远平面与张角当“档位”，短远平面 + 窄 fov 的 `scout` 只剩 `6/38`）、**LOD**（球体细分从 `lod 32` 降到 `lod 8`）。第五轴是 island 窗（`independent=true`）：不建 `Renderer`/`Scene`/PBR program/`LightBuffer`，只 `glClear` 自己的默认帧缓冲 + `DebugDraw` 画一套独立线框，证明一进程一渲染线程里两个 context 可彻底互不相干。每窗 HUD 实时打印 `SYNC/ASYNC`、`phase`、`visible x/38`、`lod`、`far`，把每个维度做成屏上可观测证据。拆为 `Profiles.{h,cpp}` + `SharedState.{h,cpp}`（只有同步窗才读的原子时钟 + worker）+ `View.{h,cpp}`（按 `Profile` 分支建/绘，含 island 特判）+ `main.cpp`（多窗接线）四组文件。
- **文档**：`doc/user/2a-window-input-cli.md` §7 新增 §7.1–§7.4 四小节（同步↔异步、per-window 视锥剔除、LOD/视距分档、完全无关的独立 context），每节配完整可编译代码片段并链到 `multi_window_levels`；`doc/user/README.md` 覆盖矩阵拆出“多窗口同步”与“多窗口异步/剔除/LOD/独立 context”两行；根 `README.md` 目录树 + demo 表、`AGENTS.md` 多窗口 how-to 同步补录。
- **验证**：全量重建（新增 `d_multi_window_levels` 目标）零告警零错误；`--quit-after 3` exit 0（Apple 驱动 `GLD_TEXTURE_INDEX_2D ... using zero texture` 为 `GeometryPass` 采样器占位纹理的良性提示、非错误）；`--shot-at 2` 逐窗抓五张（字节数 48–85 KB 各异，内容互不相同）：实测两同步窗 phase 同为 `3.84` 而 `visible` 为 `23/38` vs `24/38`（同钟不同剔除）、两异步窗 phase `2.24`/`3.24`（各自漂移）、island 窗 `INDEP-CONTEXT` 只画自己线框；全部 23 个可执行 `--quit-after 2` 回归扫描均 exit 0 零回退。

### 使用者文档扩充：覆盖每个特性 + 完整代码 + 现场 demo 链接

- **背景**：`doc/user/` 此前给的多是代码片段而非可直接编译的完整代码，且不系统地把特性链到正在使用它的 demo；尤其 `gldxwin`（窗口/输入/光标/截图/多窗口）与 `gldxcli`（命令行开关）在旧文档里几乎只字未提（第 2 章只讲基础建窗）——与“不仅 GL、还包括窗口”的覆盖要求相背。
- **新增专章 `doc/user/2a-window-input-cli.md`（①·补 窗口·输入·命令行）**：把 `gldxwin` 与 `gldxcli` 摊开讲透——生命周期钩子（`OnCreate`/`OnFrame`/`OnDestroy` + `MarkAsRenderThread` 时机）、`FrameInfo` 字段与 `App::Run`/`App::Now`、输入事件回调（`OnKey`/`OnChar`/`OnMouseButton`/`OnCursor`/`OnScroll` 与 `Key`/`KeyAction`/`MouseButton` 可移植枚举）、轮询态（`KeyIsDown`/`MouseIsDown`/`CursorPos`）、光标控制（`SetCursorCaptured`/`SetCursorVisible`/`SetRawMouseInput`）、窗口几何与动作、`CaptureScreenshot`、`SetUserData`/`UserDataAs`/`Handle()` 逃生舱、`ContextIsCurrent` 多窗断言、**多窗口 N 个独立 context 的完整骨架**，以及 `gldx::cli::Flags` 的 `on/number/integer/real/string/quitAfter/wantsHelp/printUsage`。**每特性都给能直接编译的完整代码**，并逐个链到 `src/demo/{feature}/` 现场演示。
- **扩充 `doc/user/8-advanced.md`**：自定义 `RenderPass` 由 `MyPass` 桩升为完整可编译的 `TintPass`（RAII 句柄 + `VertexArray` 成员绘制 + 帧级裸调对照）；新增 §5《`ShaderProgram` 四入口与全阶段装配》（`CreateFromSource`/两文件 `CreateFromFiles`/`CreateFromSources({...})`/多阶段文件 `CreateFromFiles({...})` + `ShaderStage` 枚举，含全 5 阶段与 macOS 细分+几何良性提示说明）与 §6《文字 HUD 与调试绘制》（`Font`/`SpriteBatch`/`TextRenderer` 完整 pass + `DebugDraw`/`Profiler`）。
- **补齐现场演示链接**：为 `3-geometry-scene`、`4-assets-loading`、`5-lighting-ubo`、`6-camera-picking`、`7-voxel-basics` 每个特性段落补 **🔗 现场演示** 行指向对应 demo（`geometry_upload`/`instancing`/`model_loading`/`pbr_lighting`/`shadow_csm`/`texture_samplers`/`ibl_environment`/`skybox`/`camera_picking`/`voxel_terrain`/`particles` 等）；第 2 章与入门页新增指向 2a 专章的导航。
- **索引**：`doc/user/README.md` 纳入 2a 行并新增“**特性 → 现场 demo 覆盖矩阵**”（窗口/输入/命令行/几何/资源/光照/阴影/采样/IBL/后期/相机拾取/体素/自定义 pass/着色器装配/HUD调试 一次排齐）；`doc/README.md` 同步章表与阅读顺序。纯文档变更，不动代码与行为。

### 新增 `geometry_shader_file` demo（多阶段着色器从文件加载）

- **背景**：四个程序装配入口里，`CreateFromSource`（内嵌 V+F）、`CreateFromFiles(vertPath, fragPath)`（两文件版，由 `shader_file` 覆盖）、`CreateFromSources({...})`（多阶段内嵌，由 `geometry_shader`/`shader_stages` 覆盖）都有 demo，**唯独多阶段文件版 `CreateFromFiles(std::initializer_list<ShaderFile>)` 零覆盖**——它能把几何/细分等可选阶段也从磁盘装配，是两文件版根本表达不了的能力。
- **新增 demo `geometry_shader_file`**（`src/demo/geometry_shader_file/`）：`geometry_shader` 的文件孪生。用 `CreateFromFiles({{Vertex,points.vert},{Geometry,squares.geom},{Fragment,points.frag}})` 从三个磁盘文件装配一顶 V+Geom+F 程序，喂 `GL_POINTS` 由（从文件加载的）几何阶段扩成方块阵——没有几何阶段就画不出方块，故“exit 0 + 截图是 4×3 方块阵”即多阶段文件装配确实编译/链接/运行的证据。沿用 `shader_file` 的可脚本验证契约：三个路径都给才走文件版（给定但加载失败 = **exit 1**），一个都不给退回与文件等价的**内嵌** 3 阶段源（`CreateFromSources`），裸跑/CI 仍安全。配套真·被加载的着色器新增在 `src/assets/shaders/file_demo/points.vert`/`squares.geom`/`points.frag`（镜像目录的例外，README 已标注）。
- **验证**：全量重建（新增 `d_geometry_shader_file` 目标）零告警零错误；三条端到端均符合契约：传三文件路径 exit 0 + 120 KB 方块阵截图、裸跑（内嵌 fallback）exit 0、传不存在路径 exit 1（报 `cannot open nope.vert`）。

### 新增 `render_passes` / `shader_stages` demo（多 RenderPass 子类 + 全着色阶段集成）

- **新增 demo `render_passes`**（`src/demo/render_passes/`，`--windows N` 默认 3）：把两条主线一次跑通——**多窗口/多 context 同步**与**一个 for 循环装配多个不同 `RenderPass` 子类**。每窗在自己的 `OnCreate` 里建一个 context-private `gldx::Renderer`：先 `AddPass` 一个 `ClearPass`（让 pass 执行顺序可见），再 **遍历 `ShapeTable()` 工厂表**逐行 `AddPass` 一个不同的 `ShapePass` 子类——`TrianglePass`（`GL_TRIANGLES`）/ `QuadPass`（`GL_TRIANGLE_STRIP`）/ `LinePass`（`GL_LINES`）/ `PointPass`（`GL_POINTS`）/ 第二个 `TrianglePass`，共 5 个图元并排旋转。跨窗只共享一个 `SharedState`（`std::atomic` 时钟 + 后台 worker，纯 std 头，worker 永远碰不到 GL），故各窗形状同相位旋转；截图连拍先 `freeze` 时钟再逐窗 `CaptureScreenshot`，三张 PNG 逐字节同源（实测 3 窗各 74900 B 完全一致），即“不同 GL context、CPU 真值同步”的直接证据。`PointPass` 走 `glEnable/glDisable(GL_PROGRAM_POINT_SIZE)` 的临时开关姿态（macOS 默认忽略 `gl_PointSize`）。拆为 `SharedState.{h,cpp}` + `Passes.{h,cpp}`（RenderPass 家族 + 工厂表）+ `View.{h,cpp}`（逐窗 Renderer 接线）+ `main.cpp`（多窗接线）四组文件，无巨型 main。
- **新增 demo `shader_stages`**（`src/demo/shader_stages/`）：把选择性多阶段装配推到**全 5 个图形阶段一次集成**——`CreateFromSources({Vertex, TessControl, TessEvaluation, Geometry, Fragment})` 装配一条完整管线，喂 4 个控制点的 `GL_PATCHES` quad，由细分控制/求值对把它细分成密集网格，再由几何阶段把每个生成的三角形重发为 `line_strip` 线框，fragment 按细分 UV 上渐变蓝→橙。截图里“被细分的线框格阵”是五阶段全部编译/链接/运行才能产生的结果（去掉细分对只剩单个 quad，去掉几何阶段则是实心填充）。GLSL 全在 `Stages.h`，`main.cpp` 只留接线与绘制，同样遵“长代码不塞一个 main”。无 Compute 阶段（4.3+，超 4.1 基线）。
- **验证**：全量重建（新增 `d_render_passes`/`d_shader_stages` 两目标）零告警零错误；`shader_stages` 端到端 exit 0 + 134 KB 截图（细分线框格阵核验通过，Apple 驱动的“SW vertex processing for EVAL_PROG + GEOM_PROG”为细分+几何共用的良性提示、非错误）；`render_passes --windows 3` 端到端 exit 0 + 三张逐字节同源的截图（三角形/四边形/线/点/第二三角形五图元可见）；全部 21 个 demo `--quit-after 3` 回归扫描均 exit 0 零回退。

### `ShaderProgram` 选择性多阶段装配（几何 / 细分着色的接入面）

- **新增（gldx 着色器）**：`ShaderProgram` 此前只有 `CreateFromSource(vert, frag)` / `CreateFromFiles(vertPath, fragPath)` 两参入口，无法装配几何、细分控制、细分求值等着色阶段，扩展性受限。现补一个泛型 `enum class ShaderStage : GLenum { Vertex, Fragment, Geometry, TessControl, TessEvaluation }`（底层值即 GL 枚举，直接 `static_cast` 进 `glCreateShader`）+ 两个聚合体 `ShaderSource{stage, source}` / `ShaderFile{stage, path}`，并新增选择性装配入口 `CreateFromSources(std::initializer_list<ShaderSource>)` 与 `CreateFromFiles(std::initializer_list<ShaderFile>)`：调用方用花括号列表按需列出要挂的阶段即可（顺序无关、每阶段至多一次）。核心 `AssembleFromSources` 先校验“至少含 vertex + fragment”（4.1 图形管线的最小集，几何/细分为可选中间级），再逐阶段编译→attach→link，任一编译/链接失败返回 `std::unexpected`（info log）并释放已建的全部 shader，绝不抛异常。**不提供 Compute**：`GL_COMPUTE_SHADER` 是 OpenGL 4.3+，高于本项目 4.1 core 基线（macOS 上限），GLAD 4.1 loader 根本不定义该常量——已在枚举注释里写明“除非抬高基线否则勿加”。
- **向后兼容**：旧的两参 `CreateFromSource(vert, frag)` / `CreateFromFiles(vertPath, fragPath)` 签名不变，内部改为转发给泛型入口，全部既有引擎着色器与 demo 零改动、行为逐字节不变。
- **新增 demo `geometry_shader`**（`src/demo/geometry_shader/`）：端到端验证选择性装配。用 `CreateFromSources({{Vertex},{Geometry},{Fragment}})` 挂一个几何阶段，喂 `GL_POINTS`、由几何着色器把每个点扩成一块带径向渐变的方块——没有几何阶段就画不出这些方块，故「exit 0 + 截图里是 4×3 方块阵」即几何阶段确实被编译、链接、运行的直接证据。纯内嵌源、无外部文件依赖，CI 安全。
- **验证**：全量重建（含 `GLFW_Template` 与全部 demo，新增 `geometry_shader` 目标）零告警零错误；`geometry_shader` 端到端 exit 0 + 120 KB 截图（方块阵核验通过）；`shader_file` 三条回归（文件加载 exit 0 + 截图、坏路径 exit 1、内嵌 fallback exit 0）无回退。

### 新增 `multi_viewport` demo + gldxwin 多窗口契约修复

- **修复（gldxwin 契约）**：`App::Run` 主循环现在每帧先 `glfwMakeContextCurrent(该窗 handle)` 再触发 `OnFrame`——此前单窗口循环恰好运行在"最后一个被 makeCurrent 的 context"上，多窗口循环则会把所有窗口的绘制全部堆进同一个 context。gldxwin 的头注释一直承诺 OnCreate/OnDestroy 在"该窗口 context current"下运行，本次把同样的保证补齐到 OnFrame（单窗口下该调用是幂等 no-op，零行为变化）。
- **新增 demo `multi_viewport`**（`src/demo/multi_viewport/`，`--windows N` 默认 3）：N 个 GLFW 窗口 = N 个互不共享的 GL context，同一场景以不同角度同步呈现。每个窗口的全部 GL 资源（PBR program、网格 VAO/VBO、字体纹理、LightBuffer UBO、Renderer/pass 链）在各自 `OnCreate` 里用**同一段确定性代码**在自己的 context 上独立创建、`OnDestroy` 里独立销毁；共享的只有 CPU 侧真值——一个 `SharedState`（`std::atomic` 的动画时钟/轨道角/心跳计数）由**后台 worker 线程**持续推进、渲染线程逐帧采样，三窗口截图的 phase/ticks 完全一致而视角各差 120°。任一窗口拖拽改变共享轨道角，所有窗口同步摆动；每帧断言"当前 context == 本窗口 context + 仍在唯一渲染线程"。
- **验证**：TSan 下 3 窗口 + worker 连跑 30s 零数据竞争；ASan+UBSan 12 组（1/3/6 窗口、截图连拍、`--windows 0/-5/999/abc`、`--shot-at nan/inf`、`--` 裸分隔）全部 exit 0 零报错；`--shot-at SEC --shot-prefix PATH` 连拍取证先冻结共享时钟再逐窗 `CaptureScreenshot`，三张 PNG 场景状态逐像素同源。gldxwin 修复后全量重建零告警，`pbr_lighting`/`debug_draw`/`camera_picking` 截图回归无回退。

### gldxwin 输入面加厚 + demo 全面去 GLFW 直调 + 巨型 main 拆分

- **新增（gldxwin 输入面）**：`Window` 从「窗口生命周期 + 帧回调」加厚为完整的**输入 proxy**——portable 词汇 `Key`/`KeyAction`/`MouseButton`/`Vec2d`（不暴露任何 GLFW 类型、不依赖 glm），5 个事件订阅 `OnKey`/`OnChar`/`OnMouseButton`/`OnCursor`/`OnScroll`，轮询态 `KeyIsDown`/`MouseIsDown`/`CursorPos`/`SetCursorPos`/`SetCursorVisible`/`SetCursorCaptured`/`SetRawMouseInput`，窗口查询动作 `Pos`/`SetPos`/`Size`/`FramebufferSize`/`Focus`/`SetTitle`/`ContextIsCurrent`，以及 `App::Now()`（glfwGetTime 的薄封装）。gldxwin 自行安装 GLFW trampoline 并**保留 GLFW user-pointer**：demo 不得再调 `glfwSetWindowUserPointer`/`glfwSet*Callback`，改用 `Window::SetUserData` 或在回调 lambda 里捕获。封装边界规则沉淀为「高频重复且代理后不露 GLFW 类型 → 收进 `Window`；稀有/窗口系统专属（raw mouse、clipboard、joystick、file drop）→ 保留 `Handle()` 逃生舱直调」。
- **新增（截图收口）**：`Window::CaptureScreenshot(path)`（gldxwin：makeCurrent + viewport 读回 + 翻转）把 PNG 编码交给 `gldx::EncodeScreenshot`（gldx 全局模块片段，stb_image_write 仍是引擎私有依赖）——两侧 GMF 声明同一 hook 避免模块界 mangling 不匹配。纯 viewport 读回的 `gldx::CaptureScreenshot(path)` 保留可用。
- **重构（demo 去 GLFW 直调）**：13 个含 `glfwGetKey`/`glfwSet*Callback`/`glfwGetTime`/裸 `GLFW_KEY_*` 的 demo 全部迁到 gldxwin 输入面；`texture_samplers` 的手写 VAO/VBO/EBO（`glGen*`/`glVertexAttribPointer`/`glDelete*`）改用引擎既有 RAII `gldx::VertexArray`/`gldx::GLBuffer`/`gldx::Sampler`（`glViewport`/`glBindFramebuffer`/`glDrawElements` 等 pass 作者合法底层操作不代理）。至此 demo 代码中再无 GLFW 常量/函数直调（`Handle()` 逃生舱外）。
- **重构（巨型 main 拆分）**：按「一个 main 别太巨大」把大 demo 拆成多文件小项目——`multi_viewport`（433 行）拆出 `SharedState.{h,cpp}`（原子共享态 + 后台 worker）与 `View.{h,cpp}`（每窗 context-private 资源与逐帧绘制），main 只留接线（→146 行）；`texture_samplers`（221 行）拆出 `SamplerPass.{h,cpp}`（两采样器渲染 pass），main 精简到接线（→58 行）；`voxel_terrain`（873 行）抽出 `Streaming.{h,cpp}`（线程池 + 生成/网格化双队列 + 上传 drain 的整块流式加载），main →681 行。拆分均不改行为，靠 demo 目录 `GLOB_RECURSE` 自动收集新增 `.cpp`，无需改 CMake。
- **验证**：全量重建 61 目标零告警零错误；`multi_viewport` TSan 3 窗口 + worker 连跑零数据竞争、三窗截图连拍正常；`pbr_showcase`/`multi_viewport`/`texture_samplers` 截图回归无回退。

### 新增 `ShaderProgram::CreateFromFiles`（可选的外部 GLSL 加载）

- **新增（gldx 着色器）**：`ShaderProgram` 补一个 opt-in 静态工厂 `CreateFromFiles(vertexPath, fragmentPath)`——读两个磁盘上的 `.glsl`（顶点 + 片元）再转发给既有的 `CreateFromSource`。读文件走 `std::ifstream`（沿用 `Font::LoadFromFile` 的姿态：先量大小、带 4 MB sanity 上限防超大/畸形文件驱动无界分配），打不开 / 读失败 / 超限一律返回 `std::unexpected`、不抛异常，在渲染线程执行（要链接 program）。**这是纯增量能力**：引擎自带着色器的单一真源仍是 `src/gldx/shader/*Shaders.h` 的内嵌 raw string，`src/assets/shaders/*.glsl` 依旧是不被读取的镜像——普通构建保持「运行期零路径 / 工作目录依赖」的 CI 安全保证不变，新 API 只留给 demo 或用户自行热加载的外部着色器。VAO/VBO/UBO/Sampler/FBO 的 RAII 封装（`gldx::VertexArray`/`GLBuffer`/`UniformBuffer`/`Sampler`/`Framebuffer`）此前已齐备，demo 亦无裸调，本轮无需再动。
- **新增 demo `shader_file`**（`src/demo/shader_file/`）：端到端跑通 `CreateFromFiles`。从 `--vert`/`--frag` 指定的文件加载并链接程序，画一个纯由 `gl_VertexID` 生成（无顶点缓冲）的全屏三角，用暖色斜渐变证明“确实有着色器在跑”而非 clear 色。语义上可脚本验证：不传路径时退回与文件等价的**内嵌**源仍能开窗口；传了路径却加载失败则 **exit 1**（“exit 0 + 非空截图”即文件路径真跑通的证据）。配套的真·被加载着色器放在 `src/assets/shaders/file_demo/triangle.{vert,frag}`（镜像目录的例外，README 已标注）。
- **仓库卫生（models 目录）**：`src/assets/models/` 新增局部 `.gitignore` 把投放内容**全量忽略**（只留 README + 这份 .gitignore 撑住目录），删除冗余的 `.gitkeep`；仓库根新增 `.gitattributes`，用**注释掉**的 `*.glb filter=lfs ...` 规则 + 步骤说明写清“将来若要版本化大模型资产，怎么开 Git LFS”（默认仍关闭，不影响三平台“克隆即可构建”）。

### 绘制原语收进 `VertexArray`（OpenGL 函数选择性封装的收口）

- **新增（gldx core）**：`VertexArray` 补三个渲染线程守卫的绘制成员 `DrawArrays(mode, first, count)` / `DrawElements(mode, count, type, offset)` / `DrawElementsInstanced(mode, count, type, offset, instanceCount)`。此前 `VertexArray` 只管 `Create`/`Bind`/`Unbind`/`AttachAttribute`，绘制仍由各处裸 `glDraw*` 发起。收进来后，**全仓库的 `glDraw*` 只出现在 `VertexArray.cpp` 一处**，绘制原语有了单一真源。这三个成员不碰绑定（`Bind`/`Unbind` 仍归调用方），是纯薄封装。
- **重构（库内 + demo 去裸绘制）**：把 `Mesh`/`InstancedMesh`/`VoxelMeshGpu`/`PostProcessChain`/`EnvironmentMap`/`SpriteBatch`/`ParticleBatch`/`DebugDraw` 内部、以及 demo 层 `shader_file`/`texture_samplers` 与 `src/main.cpp` 的 `TrianglePass` 的裸 `glDrawArrays`/`glDrawElements`/`glDrawElementsInstanced` 全部改走新成员。顺带把 `main.cpp` 的 `TrianglePass` 从手写 `GLuint vao_/vbo_` + `glGen/glBind/glBufferData` 迁到引擎既有 RAII `gldx::VertexArray`/`GLBuffer`，app 层再无手写 GL 句柄。
- **封装边界（刻意不封的部分）**：`glViewport` / `glBindFramebuffer` / `glClearColor` / `glClear` 这些**帧级 / pass 级** GL 操作**保持裸调**，不并入 `VertexArray`，也不回收到 `Renderer`。理由沉淀进 `doc/developer/design.md` §9：它们作用于“当前绑定到哪张目标、这一帧怎么清”，语义属 pass 自身而非某个 GL 句柄对象；`Renderer` 刻意只是“全局状态 + pass 排序”，清屏由各 pass 决定（阴影 pass 清深度数组层、后期 pass 清离屏 target、HUD 反而不能清），强行上收会退化成透传包装反模式。`Framebuffer` 已就近提供 `Viewport`/`ClearColor`/`ClearDepth`，够用的地方不再加壳。
- **验证**：全量重建（含 `GLFW_Template` 与全部 demo）零告警零错误；`shader_file` 端到端 exit 0 + 非空截图、`texture_samplers`/`main` 三角形截图回归无回退（绘制结果逐字节不变，仅调用路径改走 `VertexArray`）。

## v1.4.0

### 精简与安全验证（发布前体检）

- **精简**：删除 `InstancedMesh::UploadInstances()` 的私有声明——无定义、无调用方（上传逻辑早已内联进 `Create`/`SetInstances` 的历史遗留；若被引用会是链接错误，删之零风险、接口面不变）。对 gldx 全部公共头 + `gldxwin`/`gldxcli` 接口做了系统性死代码扫描：除此之外无死代码；`Window` 的 `UserData` 槽、`Chunk::SetOrigin` 等为有意保留的对称公共 API，GLSL 内联函数与头内 inline 均证实有消费者。
- **安全测试**：ASan+UBSan 构建下 11 组无头跑全净（含体素流式生成/网格化、脚本挖掘+放水、占位纹理修复路径、两条截图回读）；17 组畸形 argv 对抗输入（`inf`/`nan`/`1e300`/负数/空串/`--`/吞值/拼错功能名）全部正常退出、零 sanitizer 报错；TSan 下体素 demo 空闲 30s + 挖掘压力 25s 零数据竞争。
- **发布制品**：确认 CI 三平台均为全量 `cmake --build` + 整 `output/` 目录打包，zip 内含主可执行与全部 15 个 demo；清理了本地遗留的 pre-refactor `voxel_demo` 产物。
- **验证**：精简后全量重建干净，`pbr_showcase`/`instancing`/`voxel_terrain` 截图复验无回退（nonclear 像素 93.0% / 30.4% / 96.7%；instancing 正是被删声明所属类的使用者）。
- **CI 发布修复**：`voxel_terrain/World.h` 补 `#include <mutex>`（Linux libstdc++ 的 `<shared_mutex>` 不透出 `std::unique_lock`，macOS 构建掩盖了此缺失）；release 工作流 Windows job 钉到 `windows-2022`（`windows-latest` 镜像升到 VS 18 / MSVC 14.51 后，C++20 named modules 在 import 侧 TU 触发 STL 头 C2572/C7571 重定义风暴，v1.3.x 系列均在 VS2022 镜像上验证通过）。

### 修复（PBR 空场景根因）+ 截图验证钩子 + 两个成品 demo 的小项目化拆分

一轮“给每个 demo 真出图、逐张看像素”的验证带出的修复与工具（此前只凭 `--quit-after` 退出码判“零回退”不足为证——空窗口和满画面都 `return 0`）：

- **修复：`GeometryPass` 为未装配的 shadow / IBL 采样器补 1×1 占位纹理**（`EnsureSamplerPlaceholders()`）：PBR 着色器把 `uShadowMap`/`uIrradiance`/`uPrefilter`/`uBrdfLut` 静态声明为活跃采样器，当 demo 未装配 CSM / IBL 子系统时这些纹理单元悬空，Apple 驱动在 draw 时把整个 draw call 判为 INVALID_OPERATION 吞掉——表现为“场景全空、只剩天空/清屏色”。现在 `Execute` 在绑定真实子系统之前，先把这些采样器指向各自专用纹理单元并用类型正确的 1×1 stand-in（depth array / cube / 2D 白图，GL 4.1 无 `glTexStorage` 故用 `glTexImage*` 真实写入一个 texel 使纹理 complete）兜底；真实子系统随后紧接重绑同一单元，因此仅在其缺席时生效。这是本轮“PBR 场景全是空的”的真因。
- **新增 `gldx::CaptureScreenshot(path)`**（`src/gldx/util/Screenshot.h/.cpp`）：在帧末、swap 之前、context 存活时把默认帧缓冲回读为 RGB PNG，按当前 `GL_VIEWPORT` 取尺寸（含 Retina 缩放）。纯验证辅助，不属于任何 pass。
- **新增 `gldxwin` 环境变量截图钩子**（`App.cpp`，全部在 `GLDX_SNAPSHOT` 之后、未设即死代码）：`GLDX_SNAPSHOT=<路径>` 令 `App::Run` 在窗口 BMP 回读一帧（`GLDX_SNAPSHOT_AT=<秒>`，默认 2.0s）后自动 `Close`，给无头回归一个不依赖 demo 主动调用的取证通道。
- **两个成品 demo 拆为小 C++ 项目结构**（不再是单文件数百行、类定义全塞一处）：`pbr_showcase` 把输入回调拆到 `Input.{h,cpp}`、场景构建与资源拥有拆到 `Scene.{h,cpp}`（`ShowcaseScene`/`BuildInstancedField`），`voxel_terrain` 把世界常量与 `World`/`WaterSim` 拆到 `World.{h,cpp}`、输入拆到 `Input.{h,cpp}`、HUD pass 拆到 `Hud.{h,cpp}`；两处 `main.cpp` 只留窗口/帧循环装配。`add_gldx_demo` 已用 `file(GLOB_RECURSE CONFIGURE_DEPENDS)` 收子目录内全部 `.cpp`，新增文件免改 CMake。GPU 资源仍由 `main.cpp` 的栈式生命周期在 `glfwTerminate` 前析构（契约不变）。
- **验证**：`pbr_showcase`/`voxel_terrain` 拆分后各自重建（多 `.cpp` 编译链接通过、`GLOB mismatch` 自动重配）、出图肉眼核对无回退（棋盘地面+球阵+天空+HUD / 起伏地形+树+雾+准星）；全量 52 目标构建干净；本文件所述空场景修复经截图证实——修复前 PBR demo 只剩天空，修复后场景实体正常呈现。

### 破坏性变更 / 重构（引擎改名 `gfx` → `gldx` + 抽取 `gldxwin`/`gldxcli` + CMake 分模块拆分）

把“引擎 + 窗口 + CLI”拆成三个独立的 C++20 named module，并把引擎从 `gfx` 更名为 `gldx`：

- **引擎改名 `gfx` → `gldx`**：named module 名、`namespace gfx`→`namespace gldx`、源码目录 `src/gfx/`→`src/gldx/`（`gfx.cppm`→`gldx.cppm`）、`#include "gfx/..."`→`"gldx/..."`、`import gfx;`→`import gldx;`、CMake target `gfx`→`gldx`、option `GFX_ENABLE_ASSIMP`→`GLDX_ENABLE_ASSIMP`、宏 `GFX_NO_ASSIMP`→`GLDX_NO_ASSIMP`。OpenGL 4.1 基线、单渲染线程、GL 资源在 `glfwTerminate` 前析构的约定、主可执行 `GLFW_Template` 名与 CI 制品 `GLFW_Template-<platform>` 均**不变**；引擎公共接口面除名字外不变。
  - ⚠️ **破坏性**：外部若按名引用 `gfx` target / `-DGFX_ENABLE_ASSIMP` / `namespace gfx` / `#include "gfx/..."` 需同步改名为 `gldx`。
- **新增窗口库 `gldxwin`**（`namespace gldx::win`，静态库 + named module）：引擎无关的 GLFW 窗口库——`App` Meyers 单例（`glfwInit`/`glfwTerminate` + GL 4.1 core hints（含 macOS forward-compat）+ 多窗口帧循环 `Run`）、`Window`（构造即建窗 + `MakeContextCurrent` + `gladLoadGL`，`OnCreate`/`OnFrame`/`OnDestroy` 钩子 + `SetCloseOnEsc` + `UserData` 槽）、`WindowDesc`/`FrameInfo`/`RunOptions`。仅链 `glfw` + GLAD，**不** import 任何 `gldx` 类型；`RenderContext::MarkAsRenderThread()` 由 demo 在 `OnCreate` 首行自调。
- **新增 CLI 库 `gldxcli`**（`namespace gldx::cli::Flags`，静态库 + named module）：原 header-only `src/demo/demo_cli.h` 的 `Flags` 整体迁入（`--off/--on/--quit-after/--help` + `number/integer/real/string` 域夹范围逻辑全保留）；纯标准库、零链接依赖。
- **全部 demo + `src/main.cpp` 改为 `import gldx; import gldxwin; import gldxcli;`**：删除 `src/demo/demo_app.h`、`src/demo/demo_cli.h`；13 个单功能 demo 与 `GLFW_Template` 用 `App::Get().Run()` + 一个 `Window`（`OnFrame`）驱动；`pbr_showcase`/`voxel_terrain` 的手写生命周期迁到 `App`/`Window` 钩子，逐帧行为保持一致（画面零回退）。应用标识常量 `kAppName`/`kAppVersion`/`kWindowTitle`/`kWindowWidth`/`kWindowHeight` 从 `Platform.h` 下沉到各 demo 本地 `constexpr`；`Platform.h` 现在只留 `GLFW_PLATFORM_*` 宏与 GLAD-before-GLFW 顺序。
- **CMake 分模块递归拆分**：根 `CMakeLists.txt` 瘦身为 orchestrator（`project`/标准/`option` → `include(cmake/Dependencies.cmake)` 做 GLFW/GLAD/GLM/stb 探测 + `include(cmake/Assimp.cmake)` → `add_subdirectory(src)` → 脚本生成 + Summary）；`src/CMakeLists.txt` 逐个 `add_subdirectory(gldx/gldxwin/gldxcli)` 并定义 `GLFW_Template` 与 `demo`，每个库/可执行各持 `CMakeLists.txt`；`add_gfx_demo`→`add_gldx_demo`（链 `gldx gldxwin gldxcli`）。目标名与产物目录不变。
- **修复**：`gldxwin::App` 构造内把 `glfwInit()` 提到 GL hints 之前（先前提交误将 `glfwInit` 放在 `glfwWindowHint*` 之后，属运行期顺序 bug）。
- **验证**：`GLDX_ENABLE_ASSIMP=ON` 全量构建（gldx+gldxwin+gldxcli+`GLFW_Template`+15 demo，376 targets）、`OFF` 树配置+构建（160 targets，`model_loading` 优雅降级）；自有代码 `-Wall -Wextra -Werror` 零告警（仅 vendored stb 两类降级）；16 个可执行逐个 `--quit-after` 无头 exit 0、过滤系统噪声后 stderr 为空；`pbr_showcase`/`voxel_terrain` 回归画面零回退（`--freeze-at` 两次跑流式生成/网格计数完全一致）。

### 新增（演示重构：`src/main.cpp` 最小化 + `src/demo/{feature}` 分功能入门演示）

把演示从“两个大入口”拆成“一个最小基线 + 一个功能一个 demo”，全面展示按需装配：

- **`src/main.cpp` 收缩为最裸 hello-triangle**：一个自定义 `TrianglePass : gfx::RenderPass` 在内联 `#version 410 core` GLSL + 手写 VAO/VBO 上 `glClear`+`glDrawArrays(3)`，逐帧只填 `fbWidth/fbHeight` 的空 `RenderFrame`，不碰 `GeometryPass`/`LightBuffer`/PBR/scene。主可执行目标名 `GLFW_Template` **不变**，CI 制品名 `GLFW_Template-<platform>` 不受影响。
- **成品演示迁移（内容零回退，仅换目录 + include 路径）**：`src/main.cpp` 的完整 PBR 展示 → `src/demo/pbr_showcase/main.cpp`；`src/voxel_main.cpp` → `src/demo/voxel_terrain/main.cpp`；`src/demo_cli.h` → `src/demo/demo_cli.h`。
- **新增 13 个单功能 demo**（`src/demo/{feature}/main.cpp`）：`pbr_lighting`、`shadow_csm`、`ibl_environment`、`postprocess_bloom`、`skybox`、`instancing`、`particles`、`text_hud`、`camera_picking`、`debug_draw`、`geometry_upload`、`texture_samplers`、`model_loading`。每个只装配它演示的那一个子系统，其余留缺省。
- **共享脚手架 `src/demo/demo_app.h`**（header-only、非模块）：`demo::Run(flags, title, app)` 拥有 `glfwInit→GL 4.1 core 建窗→makeContextCurrent→gladLoad→MarkAsRenderThread→帧循环→glfwDestroyWindow/Terminate` 生命周期与析构顺序，`demo::Ctx::Loop` 拥有逐帧循环（建空 `RenderFrame`、Esc/`--quit-after` 退出、fps 窗口平均）；内含 `import gfx;`，故 demo TU 只需 include 它。`demo_cli.h` 新增字符串选项 `Flags::string()`。
- **CMake 嵌套与自动遍历**：根 `CMakeLists.txt` 删除重复的两段 `add_executable`，只留 `GLFW_Template`（从 `src/main.cpp`）+ `add_subdirectory(src/demo)`；`src/demo/CMakeLists.txt` 定义 `add_gfx_demo(<name>)`（`d_<name>` → `OUTPUT_NAME <name>` → link `gfx` → 落 `output/`）+ `file(GLOB CONFIGURE_DEPENDS)` 遍历含 `main.cpp` 的子目录——**新增 demo 免改任何 CMake**。`scripts/build.sh.in`/`run.sh.in` 尾提示改为指向 `./scripts/run.sh <demo>`。
- **验证**：`GFX_ENABLE_ASSIMP=ON` 全量构建（gfx + `GLFW_Template` + 15 个 demo 全链接）、`OFF` 树配置+构建（`model_loading` 仍链接、运行降级）；16 个 demo/main TU 用 ninja 真实命令加 `-Wall -Wextra -Werror` 零告警；逐个 `--quit-after 3` 无头跑 exit 0、过滤系统噪声后 stderr 为空；`model_loading` 在 ON/OFF 两构建树各跑一次；`pbr_showcase`/`voxel_terrain` 迁移后回归 exit 0、画面零回退。

### 变更（gfx 运行时解耦：子系统按需装配）

天空盒 / 阴影 / IBL / 后处理(泛光·HDR·MSAA) / 粒子 / 实例化都不再是“必须申请”的前提：
**最小出图路径只需 相机 + 光照 UBO + PBR 或体素程序 + 一个目标**，其余子系统不装配也能跑。解耦只落在
运行时组合层（延续“pass 内 null 守卫 + RenderFrame 聚合 + 线性 pass 列表”），不引入 render graph、不拆分区/多库。

- **渲染目标与后处理解耦**：`GeometryPass`/`VoxelOpaquePass` 不再在 `!f.post` 时 `return`。新增内部接缝 `BeginSceneTarget(f)`：`f.post` 非空时 `Resize`+`BeginScene`（原路），为空时直接绑默认帧缓冲、自行 `glClear` 渲到窗口。`PostProcessPass` 自此为可选 pass。注：直渲窗口路径不经 ACES/伽马合成，颜色空间即着色器输出（现有 demo 仍走完整链，无回退）。
- **天空盒剥离为独立 `SkyboxPass`**：原先硬编进两个几何 pass 末尾的 `skybox->Draw(...)` 抽为一个 `RenderPass`（排在开场的场景目标仍开着、`PostProcess` 之前）。不装配 = 完全不触碰 `SkyboxRenderer`/`EnvironmentMap`。
- **`RenderFrame` 按可选子系统分段**：核心只留 `camera/frustum/scene/viewProj/post(现可选)/lights/pbr/lightSetup/selected/useBloom/ortho/fbWidth/fbHeight/smoothedFps/visibleCount/totalNodes` 与裸指针 `particles`；其余归嵌套记录 `sky{box,env}`、`shadow{map,depth,sunToward,enabled}`、`ibl{enabled}`、`instances{field,prog,enabled}`、`overlay{debug,sprite,font,white,profiler,useDebug}`。默认构造 = 全空/全关。字段改名（旧→新）：`useShadow→shadow.enabled`、`shadow→shadow.map`、`depth→shadow.depth`、`sunToward→shadow.sunToward`、`skybox→sky.box`、`env→sky.env`、`useIbl→ibl.enabled`、`instField/instProg/useInstances→instances.*`、`debug/sprite/font/white/profiler/useDebug→overlay.*`。
- **`Renderer` 组合式 builder**：`BuildDefaultPipeline()` 拆为 `BuildPbrPipeline()`（等价原默认全量档，内部含 `SkyboxPass`）与新增 `BuildMinimalPipeline()`（Geometry→DebugHud，什么都不申请也能出图）。`AddPass()` 仍是唯一装配原语，builder 只是预设。
- **assimp 改为可选依赖（`GFX_ENABLE_ASSIMP`，默认 `ON`）**：`OFF` 时不检/不 `add_subdirectory` assimp 子模块、不 `link assimp::assimp`，给 `gfx` 加 `GFX_NO_ASSIMP` 宏；`ModelLoader::Load` 降级为返回 `std::unexpected("gfx built without Assimp: model import unavailable")` + 一行 stderr 提示。导出接口与签名不变，仅能力在 `OFF` 构建下降为“模型导入不可用”；体素/程序化几何/PBR 不受影响。配置摘要新增 `Assimp` 行。
- **验证**：`GFX_ENABLE_ASSIMP=ON` 下两 demo 全量构建；5 个改动 TU（`RenderPasses.cpp`/`Renderer.cpp`/`RenderFrame.h` 宿主/`ModelLoader.cpp`/两 demo main）用 ninja 真实命令加 `-Wall -Wextra -Werror` 零告警；`-DGFX_NO_ASSIMP` stub 单独编译零告警；`-DGFX_ENABLE_ASSIMP=OFF` 配 `build-noassimp` 树并构 `voxel_demo`，不拉 assimp 子模块、编译链接通过；两 demo 无头回归与逐开关 toggle（全关/全开）exit 0 且过滤系统噪声后 stderr 无报错；临时将 `main.cpp` 切 `BuildMinimalPipeline()`+`frame.post=nullptr` 无头跑几帧，确认直渲窗口出图、无 GL error（验后已还原）。

### 新增（体素 demo）

体素 demo 三个体验问题的根因修复：碰撞缺失、水不流、从下往上看丢面。

- **`Collision.h`（`src/gfx/voxel/`）**：纯 CPU 的 AABB 体素碰撞求解 `gfx::MoveVoxelAabb` / `gfx::VoxelAabbSolid`。把玩家/刚体建模成以脚底中心为锚的轴对齐盒
  （`VoxelBody{radius, height}`），逐轴移动并吸附到被穿过的格面，天然产生“贴墙滑行”；返回 `VoxelMoveResult{hitX,hitY,hitZ,grounded}`。按 solidity
  谓词模板化，无 GL、无全局状态、可任意线程调用；已随 `gfx` 模块导出。单帧位移超过一格需调用方子步进（快速移动/传送时）。
- **`VoxelPipeline.doubleSided`**（默认 `false`，行为不变）：打开后体素不透明 pass 跳过背面剔除，从下方/腔体内看地形不再丢面。

### 变更（体素 demo）

- **飞行相机改为真实碰撞**：去掉“低于海平面且脚下非空就把相机弹回 `kSeaLevel+2`”的启发式（正是“y 到某个高度下不去”的元凶），改用
  `gfx::MoveVoxelAabb` 逐帧解算脚底 AABB（眼睛在脚上方 `kEyeHeight`）：能沿墙滑行、能下到刚挖开的竖井底部；每帧位移按 ≤ 0.5 格子步进防穿透。
- **下落式水流**：新增 demo 侧 `WaterSim`（非库）。挖开水面正下方的方块后，上方的水按每 tick 下落一格的速度填充（守恒体积、到底即停、不横向
  不回流）；由每次编辑标脏的局部工作集驱动，不扫全图。`B` 键或 `--on double-sided` 切双面。
- **验证**：`Collision.h` 与水流规则各自写了纯 CPU 探针（在 `-fsanitize=address,undefined` 下跑过落地/滑行/下竖井/不穿透，与水的下落/守恒/不漂移）；
  三个改动的 TU（`gfx.cppm`/`RenderPasses.cpp`/`voxel_main.cpp`）在 `-Wall -Wextra -Werror` 下零告警；体素 demo 无头多帧跑（含 `--auto-break` 脚本挖掘与
  `--on double-sided`）无 GL 报错。

## v1.3.1

一轮“把每个开关都亲手关掉再打开、拿截图对比”的验证带出来的东西。验证方法本身也进了仓库（`src/demo_cli.h`）。

### 修复

- **粒子在 macOS 上实际上看不见**：`ParticleBatch::Draw` 未开 `GL_PROGRAM_POINT_SIZE`，而该 cap 在 macOS 默认就是关的，
  驱动因此忽略着色器里的 `gl_PointSize`，每个粒子塌成一个物理像素（Retina 下几乎不可见）。
  现在与 depth/blend 一起成对保存、开启、恢复，并在 `ParticleBatch.h` 的契约注释里写明。
  截图取证：同一固定画面下 `--off particles` 从 0.005%（与噪声同量级）变为 3.59% 画面变化。
- **`scripts/build.sh` 在 macOS 上根本配不起来**：生成的脚本用默认的 Unix Makefiles（不支持 C++20 modules）
  且不挑编译器（AppleClang 没有 `clang-scan-deps`）。现在自动选 Ninja、在 macOS 上自动导出 Homebrew LLVM 的
  `CC/CXX`（已显式给 `$CXX` 则不覆盖）、生成器/编译器与旧缓存不符时加 `--fresh` 重配，结尾提示两个可执行文件。
  这三件事 CI 与 README 早就做对了，只有生成的脚本漏了。
- **文档与 HUD 的键位文案对不上实际**：体素 README 写着按住 `Q`+`E` 减速，而代码里根本没有这两个键
  （实为按住 `Shift` 减速、`Ctrl` 下降），也没提 `Tab` 切投影；PBR 的 HUD 提示串少了天空盒的 `6`，
  README 则漏写 `6` 与 `Tab`。逐条对着 `glfwGetKey` 的调用点核过再改。
- **天空盒没有键盘开关**：HUD 会显示 `Sky ON/OFF`，但只有命令行能改。新增 `6` 键。
- **HUD 的 fps 读数与它所在的那一帧无关**：`EMA(1/dt)` 被最后卡顿的一帧主导，两个 demo 均改为固定窗口（≥ 0.5 s）计数。
- **demo 的时间驱动内容不可复现**（导致截图对比本身不可信）：carousel 用 `glfwGetTime()` 绝对值做相位（随开机时间漂移，
  且 float 化后精度损失已可比见）；体素碎屑用变步长积分（同参数两跑差 2% 画面）；脚本挖掘节拍相对上一次触发排序
  （首帧跨多步则整体平移，最后一炮落在 `--freeze-at` 内外全看帧率）。现在动画时钟是“距启动秒数”、
  碎屑走固定 120 Hz 步长、节拍锁在绝对步数边界上：**同参数两跑逐像素全等**（实测噪声底 0.000%）。
- **脚本化验证曾被真实鼠标悄悄改写**：Fly 相机无条件 `GLFW_CURSOR_DISABLED` 捕获指针，而 `MouseCallback` 把
  鼠标增量写进 `yaw/pitch`——用户在同机工作时动一下鼠标，准星就离开 `--yaw/--pitch` 放的位置。症状是同一组
  参数的两跑结果不一致：`--auto-break 25` 报出的 `blocks broken` 在 0..38 之间乱跳（一个都没命中也能报 0）。
  现在 `--freeze-at` 同时意味着不捕获指针（`ApplyCapture` 新增 `keepCursor`），手动按 `ESC` 仍可自由捕获。同一组
  参数稳定拿到 `blocks broken 25`＝请求数（25 次挖掘全部命中），HUD 末行也从 `ESC pointer captured` 变为
  `ESC pointer free`（截图为证）。

### 加固

- `Texture2D::Upload` / `Texture2DArray::Upload`：`glTexImage*` 会按 `width*height*channels` 从调用方 buffer 里读，
  所以先证明 `pixels` 至少那么长。通道数限定在 1..4（`DataFormat` 把其他值映射成 RGBA，上传格式与长度计算会不一致），
  边长/层数上限 16384 / 4096（使乘法不回绕），长度校验改用除法而不是可能回绕的乘积。
- `GeometryPass` / `PostProcessPass` / `DebugHudPass` / `ShadowPass`：只使用应用真正交出的子系统，
  入口一次判全必需指针（与 `VoxelOpaquePass` 已有契约对齐），免得一个可选特性为 null 时解空指针。
- `BlockRegistry::Append`：达到 `kMaxTypes` 后返回 `kAir` 而不是把 id 回绕到内置方块上（否则一个自定义方块会默默变成草）。

### 安全与健壮性（ASan + UBSan 对抗输入自检）

把 `Chunk` / `ChunkMesher` / `BlockRegistry` / `Noise` / `RaycastVoxel` / `Frustum` 这些 CPU 侧原语，加上图片解码，喂给一份用 `-fsanitize=address,undefined` 与 `-fno-sanitize-recover=undefined` 编译的 libgfx，输入包括 NaN、±inf、1e30、`INT_MIN` 坐标、未注册 id、越界访问、反向包围盒、畸形图片文件。UBSan 在“没崩”的情况下揪出三处真未定义行为，均已修：

- **`RaycastVoxel` 的 float→int 转换**：起点/方向只要有一个分量是 NaN、inf 或 1e30，`(int)std::floor(oA)`
  就越出 int32 表示范围（UB），紧随其后的 `lo - cell` 还可能有符号溢出。现在入口拒绝非有限的射线
  （契约已写进注释：这种射线答“未命中”而不是读出一个随机 cell），首 cell 改在 double 域算出、只在确认
  落在 `[lo, hi]` 内后才转 int，`tMax` 用等价的闭合形式一次算出（对合法输入逐位等价，且少一次舍入）。
- **`Noise::Perlin2/Perlin3` 的 `floorMask`**：同一个 `(int)std::floor(v)` 问题，`v` 来自 fbm 的倍频阶梯，
  坐标一大就 UB。Perlin 只用得到 `(int)floor(v) & 255` 和小数部分，两者对“减去 256 的整数倍”都不变量，
  所以先 `std::fmod(v, 256.0)` 折叠再取整：合法坐标逐位等价，极端坐标从 UB 变成确定的有限输出。
- **`ChunkMesher` 的跳过条件**：原来只测 `id == 0`，于是未注册的 id（旧存档的方块表、被卸载的 mod）
  虽然被 `BlockRegistry::Get` 当作 air 解析，却仍然生成贴图切片 0 的幽灵面。新增
  `BlockRegistry::IsAir(id)`（id 为 0 或超出表长），生成面与邻居遮挡判定都改用它。

- **demo 自己的命令行也在这条链上**：`strtod` 乐意把 `inf`、`nan`、`1e300` 当成合法数字，而
  `voxel_main.cpp` 里有四处 `static_cast<int>(flags.number(...))`（`--select` / `--rise` /
  `--auto-break` / `--auto-place`）——正是上面那两个探针抓到的同一类 UB（独立探针实测
  `(int)strtod("inf")` 在 UBSan 下 rc=134）。新增 `Flags::integer()`（越界饱和、NaN 落到下界）
  与 `Flags::real()`（非有限值回退默认，边界在 double 域内夹好之后再转 float），四个 int 调用点
  与 `--yaw` / `--pitch` / `--radius` 全部改用它们。`--auto-break` / `--auto-place` 另有 100000
  上限：下一行就要把两者相加，只饱和到 `INT_MAX` 会让那个加法回绕成负数。
  一点如实的区分：double→float 的越界转换在这套工具链上 UBSan 并不报（实测 `static_cast<float>(1e300)`
  rc=0，加 `-fstrict-float-cast-overflow` 也不报），所以 `real()` 是防御性收敛，不是被抓到的 UB。

- **`ModelLoader::Load` 的两处收尾**：把 8 份畸形模型喂给带 ASan + UBSan 的 libgfx（只有 `v` 没有 `f`、空文件、
  随机字节、截断的 glTF JSON、指向不存在 `.bin` 的 glTF、面索引越界、位置为 NaN/inf、材质指向一张只有文件头的
  PNG），判据不是"没崩"，而是"被接受的那些模型里，每个索引都指向该 mesh 自己发出的顶点"。两处改动：① 面索引现在由
  我们自己判界并整面丢弃（丢单个索引会打乱下面按三个一组算出的 `GeometryRange`）——OBJ importer 恰好会拒绝这种文件，
  但把这条不变式托付给"哪个 importer 碰巧跑了"不负责任；② 位置非有限时打一行 stderr，因为 NaN 顶点是合法上传、
  永不光栅化，用户的感受是"模型不见了"而不是"模型坏了"。两个 demo 都不经 `AssetManager::RequestModel`，画面无关。

- **模型文件里的一条路径引用可以走出模型目录**（纹理和 buffer 不对称）：assimp 自己把 glTF 的 buffer uri 关在
  模型目录里（绝对路径和 `../../x.bin` 都报 "could not open referenced file"），而 `ModelLoader` 的纹理路径是
  手工拼的：`dir + texPath` 对绝对引用产出 `models//etc/hosts` 这种既不是模型所指、也无法读取的字符串（一个
  真实缺陷：带绝对纹理路径的 `.mtl` 从来就没加载出过贴图），而对 `../../../../etc/hosts` 则原样交给调用方去
  打开——一条依赖已经守住的规则，在我们的拼接里漏了。现在 `LeavesDirectory()` 拒绝绝对路径、盘符与任何 `..`
  段并留一行 stderr；相对引用（含子目录）不受影响。

- **144 KB 的 PNG 能让 worker 先分配 148 MB 再被丢掉**：`LoadImageToDesc` 直接 `stbi_load`，尺寸检查在下游
  `Texture2D::Upload`（16384 上限）才做。实测一张 16500×3000 的全零 PNG（144 KB）解码后峰值 RSS 从 185 MB
  涨到 643 MB，然后被 Upload 整个拒掉。现在先用 `stbi_info` 只读头部比对上限，同一张图在 0 MB 增量上被拒。
  顺手把这个上限从两个 `.cpp` 的匿名 namespace 提到 `Texture2D.h`（`inline constexpr kMaxTextureSide`），以
  免解码端与上传端各写一份而漂移。

### 新增

- **`src/demo_cli.h`**：两个 demo 共用的 header-only 命令行开关（不进 `module gfx`）。
  `--off a,b` / `--on a,b` / `--quit-after SEC` / `--help`，以及数值选项
  `--freeze-at` / `--yaw` / `--pitch` / `--radius` / `--rise` / `--select` / `--auto-break` / `--auto-place`。
  不传任何选项时与旧行为逐位等价（`flags.number(name, fallback)` 直接回退默认值）。
- **`voxel_demo` 退出统计行**：帧数、平均/最低 fps、生成与网格化的 chunk 数、破坏方块数、存活/累计粒子数——
  流式收敛与粒子压力这类“截图看不出来”的性质自此可自证。

### 验证结果

- **对抗输入**：35 项检查在 ASan + UBSan（不可恢复）下全通过，进程退出码 0 —— 任一 UB 都会当场 abort。
  除上述 CPU 原语外还包括图片解码：10 个畸形文件（只有头的 PNG、空文件、随机字节、只有一半的 JPEG、
  声称 6000×6000 却只装 8×8 数据的 PNG）× 6 个 `forceChannels`（含非法的 `7` 与 `-3`）组合，
  20 次被接受的解码每一次都满足 `pixels.size() == width*height*channels`——正是 `Upload` 先验再交给
  `glTexImage2D` 的那个不变式。探针本身是仓外的临时工具（`/tmp/adv/advcheck.cpp`）：它是 `import gfx;` 的
  模块消费者，因为定义在 module 实现单元里的实体带着模块附着（`__ZN3gfxW3gfx5NoiseC1Ej`），
  文本 include 同一份头文件链不上。
- **畸形模型文件与退化视口**：9 份模型文件（8 份畸形 + 1 份正常立方体，正常那份是"失败不等于加载器坏了"的对照）
  与下面的视口检查合起来 29 项，在 ASan + UBSan 下全通过，退出码 0（含 0×0 / 1×1 / 超过
  `GL_MAX_TEXTURE_SIZE` 的视口、`SpriteBatch` 与 `PickRay` 的退化尺寸）。退化尺寸下驱动只报
  `GL_INVALID_VALUE` 而链路自愈：`PostProcessChain::Resize` 拒绝 0/负数尺寸保住上一个好尺寸，不可能的尺寸让 FBO
  不完整（有诊断行），下一次合法 `Resize` 即恢复；`PickRay` 在 0 高度下给出非有限射线，而加固后的
  `RaycastVoxel` 与 `RaySphere` 都拒绝它。

- **模型引用逃逸与图片解压炸弹**：探针扩到 34 项（ASan + UBSan，退出码 0），改前/改后跑同一份：绝对与越界的
  纹理引用从"返回 1 条越界路径"变成"0 条 + 一行诊断"（对照组：`badtex.obj` 的相对引用始终保留 1 条路径），
  glTF 的绝对/越界 buffer uri 两轮都由 assimp 拒收；`bomb.png`（144 KB 声称 16500×3000）的峰值 RSS 从
  643 MB（基线 185 MB）降到 185 MB（增量 0），拒收文案带上真实尺寸与上限。两个 demo 都不从磁盘读图或读模型
  （`src/assets/models/` 只有 README，几何与纹理全是程序生成的），所以这两处改动不可能影响画面；仍复跑了一轮
  12 组开关矩阵验收（常量上提重编了纹理上传）。

- **异步资产管线（两个 demo 都不跑的那条路）**：探针扩到 42 项。`AssetManager` 的 `RequestTexture` /
  `RequestModel` / `ProcessUploads` 此前从未在运行时被驱动过，现在用隐藏窗口一次覆盖完：模型无纹理（第二阶段
  会不会永远等下去）、纹理解码失败的模型、被拒的模型、读不到的图片、被头部拒收的超大图片、同一 key 重复请求。
  ASan + UBSan 与 TSan 各 42/42、退出码 0、**0 条数据竞争**。一个只属于探针的坑：`ProcessUploads` 每帧一次，
  而空转 900 次循环在 TSan 下不足一毫秒墙钟，worker 根本来不及跑完——第一版因此报“18 项仍 pending”，
  给每帧加上 1 ms 的 sleep 后同一份代码 3 帧排空。

- **对抗 argv**：两个 demo 用 UBSan 构建跑畸形命令行——`--select inf`、`--auto-break 1e300`、
  `--rise nan`、`--auto-place -inf`、`--pitch nan`、`--radius -1e300`、`--yaw 1e300`、`--off nosuch`、
  `--on bogus`、缺值的 `--auto-break`、`--freeze-at abc`、空值、`+` 与 `x`——退出码全 0，无一条 sanitizer
  报告；拼错的 feature 与非数字的值各自留下一行 stderr，而不是被静默吞掉。
- **数据竞争（ThreadSanitizer）**：三轮覆盖两条线程路径——体素空闲 25 s（1067 帧，378 gen / 486 meshed，
  worker 与渲染线程一直在交接 chunk）、体素挖掘压力 30 s（`--auto-break 60 --auto-place 40`，47 次挖掘 /
  1034 个粒子 / 366 次 remesh，即反复抢写锁）、PBR 25 s（`--on instances,debug`）。**0 warning**。
  两阶段线程约定（worker 只算 CPU、渲染线程独占 GL）在运行时拿到了旁证。

- **性能**（60 s × 3 轮，`/usr/bin/time -l`）：PBR CPU 18.3 s / RSS 117 MB；体素空闲 20.7 s / 131.8 MB /
  平均 116 fps（最低 81.5）/ `chunks gen 243 == meshed 243`（流式收敛）；体素压力（`--auto-break 200`）
  25.3 s / RSS 131.5 MB（长跑不涨）/ 平均 117.3 fps / `spawned 748`、退出时 `live 0`（粒子池全部退休，无泄漏）。
  同参数再各跑 180 s：PBR 退出码 0、RSS 114.6 MB（低于 60 s 基线的 117 MB）、`[ModelLoader]` 诊断 0 次；
  体素退出码 0、RSS 127.8 MB（基线 131.8 MB）、`chunks gen 243 == meshed 243`——三分钟不比一分钟胖，
  流式队列在长跑里仍然收敛。

12 个开关全部拿到“信号 ≫ 噪声底”的截图证据（每组噪声底 0.000%，即同参数两跑逐像素全等）：
PBR `shadow` 0.14% / `ibl` 15.4% / `bloom` 57.8% / `debug` 3.7% / `instances` 6.6% / `sky` 91.4% / `ortho` 18.7%；
体素 `particles` 3.59% / `fog` 63.5% / `sky` 36.5% / `ortho` 77.8% / `water` 4.5%（均为画面变化像素占比）。改完 CLI 的数字访问器后整轮复跑，12 项数值与改前逐项相同——默认命令行下的画面一字未动。`ModelLoader` 收尾与指针捕获两处修复之后又复跑一轮，结果文件逐字段与上一轮完全相同（含每组的绝对 `changed_px`）。

### 文档一致性

- **示例 API 与代码对不上**：`doc/user/`、`doc/agents/` 与 `AGENTS.md` 里的异步加载示例写的是
  `RequestTexture(path)` + `Find*`，而真签名是 `RequestTexture/RequestModel(key, path)`，查找方法是
  `GetTexture/GetModel`（返回 `shared_ptr`，就绪前为空）——`Find*` 从未存在过。全部示例改正，并补上
  "重复 key 被忽略"与返回类型。入门/进阶的操作与开关表补上 v1.3.1 新增的 `6`（天空盒）与 `Tab`（投影切换），
  排错速查表新增模型无贴图/模型"不见了"/图片超限三行（措辞照抄 stderr/错误串的真实前缀）。
- **`src/assets/` 三份 README 中文化**（仓库文档规范要求全中文），顺带修两处陈旧内容：模型目录的 README
  引用了不存在的 `src/utils/stb.cpp`（实现在 `src/gfx/third_party/stb_image_impl.cpp`）并据实补上本轮新增的
  两条拒收规则；`assets/README.md` 里"模型是唯一从磁盘读的东西"不属实（HUD 字体也走 `Font::LoadFromFile`），
  改为"模型/贴图与字体两类"并说明后者是可选同步加载。
- **使用者文档拆分入门小章**：原 `2-basic-usage.md` 一章塞了四个不相关主题，拆为骨架（`2-core-setup`）、
  几何与场景（`3-geometry-scene`）、贴图与模型加载（`4-assets-loading`，并入原进阶的两阶段细节）、
  光照与 UBO（`5-lighting-ubo`）四章，另新增从未进过用户文档的相机/拾取（`6-camera-picking`）与体素
  子系统（`7-voxel-basics`）两章；原进阶/排错顺延为 `8-advanced`/`9-troubleshooting`。新章每个签名先对
  头文件核实后再写（修正了初稿中不存在的 `SceneNode::CreateChild`、`World::Set`（实为 `Edit`）、
  静态形式的 `InstancedMesh::Create`、`LightBuffer::handle()` 四处）；agent 速查表同步修掉已改签名的旧写法（`PickRay` 多余的 `eye` 参数、
  `Sphere/Plane` 参数名、`InstancedMesh::Create` 实为返 bool 的成员函数），并清掉本 CHANGELOG 自己的两处
  陈旧 API 名（`Fbm2d`→`Fbm2`、`MoveUp(dt)`→`MoveUp(distance)`）；全仓 markdown 的相对链接/锚点与
  全部 `gfx::` 符号、反引号内方法名经脚本扫描零断链、零不存在的符号。

## v1.3.0

### 新增

- **体素子系统 `src/gfx/voxel/`**：`Chunk`（16³ uint16 方块存储 + 本地/越界查询 + dirty 与邻居 dirty 标记 + 包围球）、
  `BlockRegistry`（header-only，内置 air/grass/dirt/stone/sand/wood/leaves/water/snow，`solid/transparent/cutout/emissive` 属性）、
  `ChunkMesher`（纯 CPU、可在 worker 线程跑：相邻不透明面剔除、同种方块互剔皮肤、逐顶点 4 档 AO + 方向 tint、
  输出 opaque / transparent 两份网格）、`VoxelMeshGpu`（一条 chunk 的 GPU 记录，`Update` 原地换缓冲）。不做 greedy meshing。
- **`Texture2DArray`**：一方块一个纹理层，生成完整 mipmap 链，语义对齐 `Texture2D`；层间隔离彻底规避图集 bleed，
  顶点只需携带一个 layer float。
- **`Mesh::Update(MeshData&&)`**：glBufferData 整缓冲 orphan 重传、VAO 复用，chunk remesh 不再重建 GPU 资源。
- **`VoxelOpaquePass` / `VoxelTransparentPass`**：chunk 不进 `Scene` 节点图，pass 直接持有渲染记录列表，
  按相机距离降序（back-to-front）绘制透明流并关掉 depth-write，不透明流与 cutout（树叶）同批走 alpha cutoff；
  两者都做包围球视锥剔除。
- **`VoxelShaders`**（GLSL 410）：采样 `sampler2DArray`，顶点 light 通道调制 + `LightingBlock` 平行光近似 + 雾 + 水面 uv scroll。
- **`RaycastVoxel`（DDA）**：`src/gfx/camera/VoxelRay.h`，Amanatides & Woo 逐格步进，header-only 纯函数，
  对 solidity 谓词做模板参数（chunk / chunk 网格 / 扁平数组皆可），返回命中格 + 进入面法向 + 距离，放置方块不必二次查询。
- **`Camera` 飞行接口**：`SetYawPitch(yaw, pitch)` 与 `MoveForward/MoveRight/MoveUp(distance)`（参数是世界单位距离，`速度×dt` 留在调用方游戏层），原有 orbit 行为不变。
- **`Noise`（`src/gfx/util/`）**：seeded 排列表的 Perlin 2D/3D + `Fbm2(x, y, octaves)` + `ToUnit`；确定性、无全局状态、worker 线程安全。
- **`ParticleBatch`**：POINT sprite 批次，`Spawn/Update/Draw`，着色器内按 lifetime 缩尺寸与淡出（挖掘碎屑、放置反馈）。
- **线性距离雾**：`LightingBlock` 尾部追加 `fogColor` / `fogParams`，`LightSetup` 加 CPU 侧字段，PBR / Instanced / Voxel
  三条 fragment 程序统一 `mix`；默认关闭，未开启时既有场景视觉零变化（2D 精灵不雾）。
- **`voxel_demo` 可执行目标**：第二个 target（`src/voxel_main.cpp`），fBm 高度场地形 + 水位 + 树，
  worker 生成/网格化 + 渲染线程限量上传，飞行相机、DDA 破坏/放置、碎屑粒子、雾与 HUD；
  `scripts/run.sh [target]` 据此选择运行目标。世界层（chunk 网格、流式策略、地形生成、编辑规则）刻意留在 demo 侧。

### 边界（本轮不含，留作后续增量）

- 火把光 flood-fill 传播、greedy meshing、方块实体 / 生物 / 合成 / 存档 / 网络；`Chunk` 尺寸固定 16³。

## v1.2.0

### 新增

- **正交投影切换（Tab）**：`Camera` 增加 `SetOrthographic` / `ToggleProjection`，正交盒高度按当前
  fov + 轨道半径匹配透视取景；天空盒改用 `SkyboxViewProj`（恒为去平移的透视盒），在正交模式下仍正确。
- **`scripts/release.sh`**：一键把版本号同步到 `Platform.h`、`CMakeLists.txt`、`README.md`、`AGENTS.md`
  等全部锚点（可选 `--commit` / `--tag`），根治发布时源码版本与 tag 漂移；脚本刻意不 push、不建 Release。

### 修复

- **鼠标拾取选错物体**：`PickRay` 原以「远平面反投影点 − 眼位」构造射线且直接吃 GLFW 窗口坐标，
  在 Retina（内容缩放 2×）下整条射线被压向左上半、正交模式下更是方向全错。现改为反投影近/远两点
  构造与投影无关的射线，拾取坐标先按窗口尺寸归一化再乘 framebuffer 像素。
- **Bloom 对 PBR 材质无效果**：亮度过阈原为 1.0，而球体线性 HDR 仅 0.2–0.9 几乎全被键掉；且上一版
  为保小高光改的全分辨率让光晕只剩几像素不可见。现阈值降到 0.35、bloom 缓冲回半分辨率配 6 次宽模糊、
  强度 2.0，方向光高光 ×3 抬进 HDR，材质高光点终于长出柔光环。
- **GL 状态泄漏**：上一帧 HUD / sprite / debug 段关闭的 `GL_DEPTH_TEST` / `GL_CULL_FACE` 未复原，
  泄漏进本帧导致级联阴影图空、HUD 被剔除、正/背面剔除失效。`CascadedShadowMap` / `EnvironmentMap` /
  `SpriteBatch` / `DebugDraw` 各自显式设定所需状态，不再依赖上游段善后。
- **字体重影 / 糊成一团**：`Font` 里 `stbtt_packedchar` 的位图像素以整数除法算 UV 致截断为 0（全部采样
  图集原点），且用图集包围盒（过采样下是 bake 空间的 2×）当 quad 尺寸使字形拉伸重叠。改为浮点除法算 UV、
  用 `xoff2-xoff` 的真实 bake 空间跨度算 quad 尺寸。

## v1.1.0

### 新增

- **按读者角色重组的文档体系**：`doc/user/`（入门 / 基础 / 进阶 / 排错四篇，按难易递进）、
  `doc/developer/`（设计 + 线程安全，已全量中文化）、`doc/agents/`（面向 agent 的
  环境搭建与写程序运行手册），入口见 `doc/README.md`。
- **`AGENTS.md`**：仓库根的 AI agent 速查（关键事实 / 逐平台命令 / 文件地图 / 硬约束 / 报错→修复）。
- **`CMakePresets.json`**：macOS 上把编译器钉到 Homebrew LLVM，使命令行与 CLion 都能正确
  配置 C++20 named module（`condition: Darwin`，不影响 Linux/Windows 与 CI）。
- **`CHANGELOG.md`**：本文件。

### 修复 / 健壮性

- **`Font::LoadFromFile`**：校验 `tellg()` 得到的大小，`<=0` 或超过 64 MB 直接返回错误，
  杜绝畸形或超大字体文件驱动无界分配（潜在崩溃 / DoS）。
- **`ThreadPool::WorkerMain`**：为每个出队任务套 `try/catch(...)`，防止任务抛异常逃逸出
  工作线程顶层触发 `std::terminate`；异常任务被丢弃，关联 `std::future` 以 `broken_promise` 呈现。

### 重构

- **演示 `main.cpp`**：把 `1..5` 五段重复的按键切换边沿检测收敛为一个 `edgeToggle` lambda。

### 文档一致性

- `thread-safety.md` 补充 `ThreadPool` 顶层异常兜底说明；`src/assets/models/README.md` 等
  指向开发者文档的链接随目录重组更新。

## v1.0.0

首个正式版本：跨平台 OpenGL 4.1 Core / PBR 图形引擎 `gfx`（以 C++20 named module 交付的静态库）
与交互式演示应用。

- **渲染**：PBR 金属/粗糙工作流、级联阴影（CSM + PCF）、基于图像的照明（IBL：辐照度 / 预滤波 /
  BRDF LUT）、HDR + MSAA + Bloom + ACES 色调映射、天空盒。
- **架构**：分层子系统 + 单向依赖；线性渲染 pass 链（Shadow / Geometry / PostProcess / DebugHud）；
  场景层级 `Scene`/`SceneNode`/`Transform`；两阶段异步资源管线（后台解码、渲染线程上传）。
- **工具**：精灵批次 + 位图字体 HUD、GPU 实例化绘制、视锥剔除、调试线框、CPU 拾取、CPU+GPU 帧分析。
- **平台**：Windows / macOS / Linux；依赖 GLAD / GLFW / GLM / STB / Assimp；三平台 CI 发布。
- **线程安全**：GL 仅在单一渲染线程，辅以线程亲和断言、move-only RAII、`std::expected` 错误传播。
