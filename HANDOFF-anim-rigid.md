# 交接：anim-rigid demo 的未解决问题

写给下一个 agent。仓库 `/Users/greenhandzdl/Documents/GitHub/glad-cmake-configure`，
先读 `AGENTS.md`（那里的约束优先于本文）。本文上一版列的三个问题**已经解决并复测**，
下面写清「怎么证的」与「剩下什么」。

## 0. 构建与验证

```bash
CMK=$(ls -d /opt/homebrew/Cellar/cmake/*/bin/cmake | head -1)
"$CMK" --build cmake-build-debug --target d_anim-rigid      # 二进制在 output/anim-rigid
```

冻结快照（本项目唯一的像素级验证手段）：

```bash
GLDX_SNAPSHOT=/tmp/a.bmp GLDX_SNAPSHOT_AT=9.0 ./output/anim-rigid \
  --off hud --freeze-at 1.0 --quit-after 12 --action idle \
  --distance 2.2 --target-y 0.85 --yaw 0.0 --pitch 0.12 --fov 40
# 出图 2560x1520，bmp；`--quit-after` 必须大于 `GLDX_SNAPSHOT_AT`，否则永远不拍（踩过）
```

## 1.（已完成）冻结快照不可复现

**上一版症状**：同一个二进制、同样的 argv，连跑两次得到不同像素（1697~14803 px，
`[settlehash]` 三次 5.108 / 4.884 / 4.913）。

**根因**（不是弹簧、不是呼吸时钟、不是探针复用）：结算的**门槛**判错了。

```cpp
if (view.freezeAt > 0.0f) { ... 复位弹簧 + 跑 600 步结算 ... }   // 旧
```

`view.freezeAt > 0` 是「命令行要求冻结」，不是「时钟已经停住」——**第一帧就满足它**。
而 `FrameInfo::time` 是在 `onFrame` **之前**采的（`App::Run` 里 `now = glfwGetTime()` 在回调前），
所以模型加载那次几秒的阻塞不在里面，第一帧拿到的 t 是「窗口/上下文/字体初始化花了多久」，
实测 0.19~0.26 s 且每次运行不同。于是：结算被喂进 t≈0.2 s 的姿态，快照却在 t=1.0 s 的姿态上画；
两次运行连喂进去的姿态都不一样。这也解释了为什么「复位弹簧」和「呼吸时钟跟着动画时钟走」
都治不好——它们改的是**解算器**，而错的是**输入**。

**改法**（`src/demo/anim-rigid/main.cpp`）：

1. 门改成 `view.clock >= freezeAt`（`view.clock` 就是 `min(info.time, freezeAt)`，只有越过之后才恒等于它）。
2. 结算循环每一步 `character.pose = settleBase` 再施加角度。原来 `Solve` 的写回是
   `local[bone] *= rot`，600 步连着叠会把世界矩阵转过 600 次——而循环里的探针、摆腿信号、
   `tuck` 的侧向符号全在读那个世界。
3. 结算结束后把 pose 还原成 `settleBase`：紧接着的常规二次运动还会用 dt=0 再施加一次角度
   （dt=0 只跳过积分、不跳过写回），不还原就等于同一份旋转乘两遍。

**复测**：九种动作（idle/walk/run/crouch/crouchwalk/attack/jump/sit/swim）+ walk 的
0.5/2.0/3.0/9.0 s 四个冻结时刻 + run/swim/sit/jump/attack 各一个，**每个跑两次，
`cmp -l` 差 0 字节**。核对命令：

```bash
for i in 1 2; do GLDX_SNAPSHOT=/tmp/d$i.bmp GLDX_SNAPSHOT_AT=9.0 ./output/anim-rigid \
  --off hud --quit-after 12 --freeze-at 1.0 --action walk \
  --distance 2.2 --target-y 0.85 --yaw 0.0 --pitch 0.12 --fov 40 >/dev/null 2>&1; done
cmp -l /tmp/d1.bmp /tmp/d2.bmp | wc -l     # 期望 0
```

## 2.（已完成）走路时裙摆那道撕开的三角翻片

上一版把这件事归给蒙皮权重（"下摆顶点的主导影响是大腿骨"）。**不是**：
`GLDX_NO_SECONDARY=1`（整条二次运动链关掉）时同一帧的裙摆是**完整锥面**，所以是
`gldx::ChainSolver` 的摆腿驱动把相邻两片推向了相反方向。

根因两处，都在 `src/gldx/anim/SecondaryMotion.cpp`：

* 每片裙片的"朝外"方向量的是 `bonePos - chain[0]`，而 `chain[0]` 只是**第 1 片裙片的根**，
  不是身体轴（实测各片根部相对它的侧向偏移 -0.071~+0.198 m）。对面那几片的指向会**穿过身体**，
  于是 `sideSign` 被分到错的一侧，相邻两片拿到方向相反的 `gaitSwingL/R`。
* `side`/`fwd` 是从 `(0,0,1)` 推的，隐含假设"身体正对世界 -Z"；转身时实测 `fwd` 只取到 ±0.85。
  而且左右是**硬切**（`sideSign >= 0 ? L : R`），中线两侧紧挨着的两片必然拿到反号。

改法：中线取各片**根关节的水平重心**，`side`/`fwd` 取**链根骨的世界轴列**，左右按侧向分量
线性混合（`wl = clamp(0.5 + 0.5*lat)`）。实测摆腿角从 `-0.093 / +0.180`（相邻两片差 0.27 rad）
变成 `-0.032 / +0.120`（差 0.15 rad），画面上翻片消失、裙摆回到锥面。`tuck` 的侧向符号也改用同
一个中线（原来同样分错边）。

**还留着、但属于资产而不是动画**：下摆花边在 4× 放大下能看到锯齿缺口。整条链已经走完：

1. `GLDX_NO_SECONDARY=1` 下缺口一模一样 ⇒ 不是解算。
2. 整体关剔除（`glDisable(GL_CULL_FACE)`，1938 字节变化）缺口消失——但把整圈裙子的**未受光内壁**
   露出来，读数比缺口更差，所以这不是解法。
3. 于是查"资产自己有没有声明双面"：加载器**一直在解析** `AI_MATKEY_TWOSIDED`
   （`SkinnedMaterial::twoSided`）却**从没人读过**。现在补了 `RiggedModel::isTwoSided()` 和
   demo 的 `--on twoside`（逐材质、默认关）。实测这份 PMX **一个材质都没标双面**——
   `--on twoside` 与默认**逐字节相同**（0 字节差），所以它对这具资产是个空开关。

结论：缺口是单面薄片的背面被剔除，这份资产没给可用信号。要修只能重刷权重（给它厚度）或
改几何。默认保持现状，因为强行不剔除是净亏。`--on twoside` 留着是因为它是唯一能表达
"这块面是单面薄片"的资产信号，换一份老实标了它的资产就直接可用。

## 3.（已完成）`crouch` 与 `crouchwalk` 不是同一帧

`--on report` 那一行是这条不变量的**测量**：

```
[anim-rigid] crouch == crouchwalk@phase 0.00: t=0 pose 2.359491e-01, drawn palette 3.689807e-01 (both must be 0)
```

上一版一直打印这个失败值（0.236），只是没人看。根因：`Setup.cpp` 里 `crouchSource` 用
`character.tune`（**站立**步态）构造，而 `crouchWalkSource` 用的是收窄过的 `crouchTune`
（`hipSwing*0.54`、`kneeSwingFlex*0.55` 等）。两个源用的根本不是同一条曲线。
改法：把 `crouchTune` 提出到块外，`ProceduralCrouch` 也用它构造（它内部只会再把 `crouch` 拉到 1）。
现在那一行是 `t=0 pose 0.000000e+00, drawn palette 0.000000e+00`（呼吸项在 t=0 恰好为 0），
`worst over a breath 3.000e-02` 是刻意保留的呼吸幅度。

顺带：`switch (view.requestAction)` 里漏了 `CrouchWalk`（demo 唯一的 `-Wswitch` 告警），补上并让它
和 `Crouch` 共用一组握持值——蹲下和蹲走是同一个动作的两个时刻，手指不该跳。

## 3.5（已完成）手与裙摆的穿模

上一轮交接时「手在裙里」只在截图上看见，量化判据是 `GLDX_PEN` 里的 `handToSkirtCloth`
（手胶囊表面到最近布面采样点的间隙，负=穿透）。本轮修完后的结论与四条根因：

1. **手胶囊太小**：12 cm 长 / r=0.05 只盖到掌心，MMD 手套 15–20 cm。放大到 18 cm / r=0.06、
   另加一段 12 cm 掌面横向胶囊。`Probes.cpp` 按 `abs(r−0.050)` 认手胶囊，**改半径必须同步
   改这两处**（第一轮就栽在这里：`handToSkirtCloth` 恒 +1e9，手胶囊根本没被识别）。
2. **写回用了碰撞前的 `rot`**：碰撞改了 `angle_` 后写回 `local *= rot`，修正推迟一帧。
   修后 run f=2.0 的 hem 从 −0.0362 → −0.0199。
3. **旋转解不开的情形，平移也解不开**：布面采样点离裙骨原点只有 1~2 cm，杠杆臂与推出方向
   近乎平行，每步修正 0.003 rad。叶子关节平移兜底（`GLDX_LEAFOFF=1`）实测效率仅 23%，
   **默认关**，留给真正的 PBD。
4. **真正有效的是把手移出去**：`GLDX_ARMCHK` 显示 run 双手侧偏只有 −0.03~−0.05 m，而裙摆
   下摆半径 0.15~0.25 m。给 walk/run/jump 加**绕 `up` 轴的横向外展**（`armAbduct`，两臂镜像
   **取反**——绕 `side` 是自旋、绕 `up` 原符号把手推**向**中线）。幅度扫描到 **0.75 rad
   （≈43°）** 才让九动作 × 八相位 72 个点上「手穿模」只剩 2 处且 ≤1 cm。下摆残留里
   sit −0.018、attack −0.027 是 §6 已记录的 skirtFlare 取舍。`GLDX_ARMABDUC` 可扫描。

确定性不受影响：六动作 × 三次运行 md5 全同（`--freeze-at 1.5`）。详见
`doc/developer/cloth-collision.md` §12。

## 3.9 ⚠️ 下一轮必须先读：上一轮的失误与未完成任务

**写给接手的 agent，先看这一节再动手。**

### 3.9.1 我做错的一件事（已还原，但要引以为戒）

用户反馈「画面卡顿」后，我对 `PaletteStage.cpp` 的贴地循环做了三项优化
（删掉一趟全量蒙皮的死循环 `low`、把 `mat4*vec4` 换成只取 Y 行的
点积、把 `std::find` 换成按骨索引的掩码）。**性能确实从 36 ms/帧
降到 7.3 ms/帧（palette 32 → 3.2 ms）**，但我**没有先跑冻结快照
md5 门禁就把效果给用户看了**，用户看到的是动作变形的画面。

复盘时 我甚至已经启动了 md5 对比任务（opt_* bmp），但**没有等它出结果
就继续往下做了**——这违反了本仓库最核心的一条验证纪律（见 §0）。

**已还原**：`git checkout -- src/demo/anim-rigid/PaletteStage.cpp`，
重编译后 walk/run/sit 的 md5 与重构后已验证的值逐字节一致
（walk 04cb1bd9 / run ee10fb56 / sit c501701b）。

**教训**：任何触碰 palette/蒙皮/贴地的改动，必须先跑 md5 门禁、确认
与基线逐字节一致（或明确记录哪些快照变了、为什么变了），才能交给用户。
理由：贴地循环的输出直接决定角色在画面里的**垂直位置**，而它的判据
（"最低顶点"）对蒙皮矩阵的每一行都敏感——把 `mat4*vec4` 换成"只算 y
那一行"时，浮点求和的**顺序**会变，1 ULP 的差异经 `ApplyLift` 放大后
可能改变角色贴地的高度，画面上就是"动作变了"。

**下一轮如果要重做这个优化**（值得做，收益 4.4×），正确的顺序是：
1. 先写一个"优化前后 `now` 逐位相同"的单元测试（用固定的 palette +
   固定的 probeVerts 喂两个实现，比对 float 位模式）；
2. 一次只改一处，改一处跑一次九动作 md5 门禁；
3. 全部通过后再交给用户。
死代码 `low` 那一趟是**纯删除**（结果不被使用），可以单独先做、单独验证，
风险为零——上一轮把它和另外两项混在一起提交，是第二个错误。

### 3.9.2 用户最新指令 —— **已完成（见 §3.10）**

> 原指令保留在此，供查证。实际修法与当时设想不同：没有"调肩"，而是把 pose 全部
> 还原成 origin/master、改由布面让位。详见文末 §3.10。


> "另外还是有部分穿模，尝试解决一下。比如手与身子穿模，你调下肩的参数就好了，
> 不需要加碰撞"

**明确要求：调肩部参数，不要加碰撞。** 这一轮没有做。方向提示：

* 现有旋钮：`ProceduralWalk.h` 的 `clavicleRoll`（肩胛跟随，0.045）、
  `armOut`（绕 forward 抬臂，0.12）、`armAbduct`（绕 up 外展，0.75——
  这个值是为"把手推出裙锥"调的，可能过头了，先扫 0.45/0.55/0.65 看画面）。
* 手与**身子**（躯干）穿模与手与**裙摆**穿模是两件事：前者是手臂整体太贴身，
  后者是手落在裙摆半径内。调肩（clavicle 外旋 / armDown 减小）影响前者；
  调 armAbduct 影响后者。别混。
* 验证手段：`GLDX_ARMCHK=1` 打印每动作双手的侧偏（相对髋），配合
  `GLDX_PEN=1` 的 `handToThighAxis`。**改之前先扫基线，改之后对比**。

### 3.9.3 卡顿（未完成，已定位但未修）

`GLDX_PROFILE=1`（FrameLoop.cpp 里有分阶段计时，env 门控，零开销）实测：
**palette 阶段 32 ms / 帧，占总帧时 36 ms 的 89%**。pose 1.4、cloth 2.5、
render 0.27。三个来源（按收益排序）：

1. 贴地循环最多跑 4 趟全量蒙皮（20 020 顶点 × 4 影响 × 16 乘加/趟）。
2. 死代码 `low` 一趟（纯浪费，删除零风险——**上一轮已验证它单独删除是
   安全的**，可惜和另两项混在一起被整体还原了）。
3. sit 时 `std::find` 在 300 个链骨上线性查找 × 20 020 顶点。

**结论**：帧率问题在 `PaletteStage.cpp`，不在渲染也不在布料解算。
先删死循环（零风险、预计省 ~8 ms），再考虑 1 和 3——**每一项都要单独
过 md5 门禁**。


## 4. 还没做的（按风险排序）

1. ~~**`window.OnFrame` 的 lambda（约 1010 行）** 抽成函数~~ —— **已完成**。
   现在是 `FrameLoop.h` 的 `anim::FrameContext` + `FrameLoop.cpp` 的 `anim::RunFrame`；
   `main.cpp` 1524 → 528 行。捕获量实际是 17 个（`window` 也要，函数体用了 7 次；
   `hudRaw`/`modelPath`/`flags` **一次都没用**，所以没进结构体）。搬法是机械的：函数体
   逐字搬过去、开头用引用重新绑定原名，所以评审只需对比两段文本。验收判据是
   **六动作 × 三次冻结快照的 md5 与搬运前逐个相同**。
   连带修掉：`HudPass.h` 的 `MakeSolidDesc` 原来是非 inline 自由函数，两个 TU 包含后
   链接期 duplicate symbol（仓库本来就有这条规则，只是之前没被触发）；`FrameLoop.cpp`
   必须 `import gldx; import gldxwin;` 都在 demo 头文件**之前**。
   之后又把两个大阶段继续抽出去，全部逐字节等价（九动作 × 三次运行 md5 与抽取前
   相同）：`ClothStage.{h,cpp}` 的 `RunSecondaryMotion`（二次运动 + 冻结结算，332 行）
   与 `PaletteStage.{h,cpp}` 的 `BuildGroundPalette`（蒙皮 + 贴地，254 行）。现在的
   文件结构：`main.cpp` 528（装配）/ `FrameLoop.cpp` 527（编排 + 相机 + 渲染）/
   `ClothStage.cpp` 332 / `PaletteStage.cpp` 254，全部落在 500~600 行以内。
2. ~~**约 27 个 `GLDX_*` 探针块（约 620 行）** 混在帧循环里~~ —— **已完成**：六个探针
   （`ProbePenetration`/`ProbeSkirtTrace`/`ProbeSkirtSymmetry`/`ProbeHairTip`/
   `ProbeTwistCheck`/`ProbeLimbsAndHands`）都在 `Probes.h/.cpp` 里，帧循环只剩 5 行调用。
   留下的 `std::getenv("GLDX_*")` 是**调参旋钮**（`GLDX_CURL`/`GLDX_SKIRTLIFT`/`GLDX_ARMABDUC`…），
   它们 ad-hoc 地覆盖 tuning 字段，不属于探针。
3. 上面第 2 节那个"单面薄片花边"的锯齿（资产侧）。

## 5. 重构/调试时踩过的坑（会再踩一次）

* **头文件里不许 include 引擎头**：`gldx` 是 C++ 模块，include 它的头会报
  `declaration ... follows declaration in module gldx`。照 `glass_water/Scan.h` 的做法：
  头文件只写注释 "NOTE: names gldx types, so include AFTER `import gldx;`"。
* **头文件里的自由函数必须 `inline`**，否则每个包含它的 TU 都生成定义，链接期 `duplicate symbol`。
* **搬代码块时 `namespace {` / `}` 会跟着搬**，导致命名空间提前闭合、后面的类型跑到全局作用域，
  报 "did you mean `anim::X`" 这种看起来毫无道理的错。搬完立刻用括号配平扫一遍。
* **`--on report` 是 `ReportGait`**，它**会写** `character.runGroundOffset/runGroundReady`
  （跑一次取整周期最低点），所以签名是 `Character&` 不是 `const Character&`。
* **判定"链解算有问题"最快的开关是 `GLDX_NO_SECONDARY=1`**：它把整条二次运动关掉，
  剩下的就是姿态/蒙皮本身。上一版把一个解算 bug 误判成权重 bug，就是没先跑这个对照。

## 6. 已知但不用管的

* `GLDX_PEN` 的穿透数值是保守下界（骨骼中心到探针、固定半径 0.11 m）。九种动作各扫 5 个相位的复测：
  idle/crouch/swim 0.000、walk 0.047、crouchwalk 0.024、attack 0.048、jump 0.056、run 0.093、**sit 0.081**（
  与上一版同量级，说明这次改动没有把腿推进裙子里）。目视（正面 + yaw 0.6/1.05/1.4/2.4）没有找到实际切口。
  **注意 `GLDX_PEN` 读的是 `character.pose`，看不到座姿的 skirtFlare**——那个 hack 改的是 `palette`，
  所以扫 skirtFlare 时 pen 恒为 0.0713、必须看图。
  要更硬的判据就得改成布面**表面**到探针的距离，那需要把网格求出来。
* **座姿的裙摆是一块平板，这是有意的取舍，别再调**。`skirtFlare` 把裙片沿半径推出去，现在取 0.20 m
  （而裙锥半径本身只有约 0.25 m），所以坐下去裙摆像一个圆盘。扫过 0.20 / 0.12 / 0.06 / 0.00：
  0.12 以下就开始在大腿处露白（前片被膝盖顶穿），0.00 时腿直接穿出裙面。也就是说现在的值
  是"最不容易穿模"的那个点，压小只是把"裙子像硬圈"换成"膝盖穿出来"。
  默认值已由 `GLDX_SKIRTFLARE` 之外没有旋钮，改之前先按上面的四个值各拍一张。
* 相机拖拽只验证到 "`Drag → Apply → 渲染` 是通的"（合成拖拽改变 625996 像素），
  真实鼠标事件那一层在这台机器上验不了（无 Quartz / cliclick 类工具）。已加兜底：
  每帧用 `MouseIsDown` 回查物理按键。

## 7. 环境变量速查（都是在 `src/demo/anim-rigid/*` 或 `SecondaryMotion.cpp` 里 `getenv` 的）

```
GLDX_SNAPSHOT / GLDX_SNAPSHOT_AT / GLDX_PEN / GLDX_SKIRTTRACE / GLDX_SETTLEHASH
GLDX_NO_SECONDARY / GLDX_NO_RESET_SETTLE / GLDX_NOBREATHE / GLDX_NO_MODEL_CACHE
GLDX_GAITDBG / GLDX_INPUT / GLDX_SIM_DRAG / GLDX_PRESS_AT+KEY / GLDX_PRESS_AT2+KEY2
GLDX_SKIRTLIFT / GLDX_SKIRTFLARE / GLDX_SKIRTSYM / GLDX_GAITLIFT / GLDX_GAITLOW
GLDX_CURL / GLDX_TCURL / GLDX_CURLAXIS / GLDX_ARM / GLDX_ARMPHASE / GLDX_ELBOWDIR
GLDX_ARMABDUC     # 扫 armAbduct 外展幅度（walk/run/jump 的手-裙距离直接受它控制）
GLDX_PROFILE      # 帧内分阶段计时（pose/cloth/palette/render），查卡顿用
GLDX_COLLDEEPEST / GLDX_COLLRELAX / GLDX_COLLADAPT / GLDX_COLLOMEGA / GLDX_LEAFOFF
GLDX_HANDDBG / GLDX_OFFDBG / GLDX_PENWHO / GLDX_SETTLEINPUT
GLDX_BONES / GLDX_CHAINS / GLDX_PROPS / GLDX_AXES / GLDX_MAT / GLDX_DUMP_JOINTS ...
GLDX_SKIRTDRIVE   # 每片裙片的 lat/fwd/sw/gx/gz 与弹簧角，查"哪一片在乱动"
// 另：`--on twoside` 逐材质按资产的双面标记关剔除（默认关，对这份资产与默认逐字节相同）
```

## 3.10（已完成）动作回到线上版本 + 手/裙穿模由布面让位修复（2026-11-29）

**问题**：上一轮 armAbduct=0.75（≈43°，绕 `up`）清了手-裙间隙，但把垂在体侧的手臂
扫向身体**前方**，walk 像"伸手去够东西"——与线上版本 origin/master 的自然步态不同。
用户要求：动作不变、穿模要修。

**改法**：

1. `src/gldx/anim/ProceduralWalk.{h,cpp}`、`ProceduralRun.{h,cpp}`、
   `ProceduralJump.{h,cpp}` **逐字节还原成 origin/master**（删除 armAbduct 字段与旋转，
   含 ProceduralRun 里那行重复/不对称的 `rotate(armUp[R], up, +tune.armAbduct)`）。
   判据：`git diff origin/master -- <这六个文件>` 为空。
2. 穿模改在 `src/demo/anim-rigid/PaletteStage.cpp` 的 palette 层：蒙皮后、贴地前，
   量手胶囊 vs 裙面采样点的负间隙，把被插到的裙骨沿水平径向推开，迭代 3 轮。
   pose 完全不改，所以动作与线上版本一致。
3. `Probes.cpp` 的 `ProbePenetration` 改为读 `palette[i] * restWorld[i]`（画出来的状态），
   否则看不见 palette 层修正。

**复测**：九动作 freeze 1.0 的 `handToSkirtCloth`（drawn 口径）全部为正，
walk +0.073/+0.053、run +0.065/+0.075、crouchwalk +0.071/+0.069、attack +0.053/+0.052、
jump +0.070/+0.074、sit +0.137/+0.070、idle/crouch/swim +0.08/+0.05/+0.15 以上。

**侧视（yaw=±90°）**：online 版本能看到 MMD 平片袖从蓝裙面里切出来（同一机位 A/B
已证：origin 也有）。按用户指出的物理行为——**手臂把裙子往里面收**——前臂+袖片这一路
改成：布比手臂更靠外时朝髋轴收（−radial），手/上臂仍沿 p−q 向外撑开。收进来后袖片
完整落在裙面外侧、裙形不塌。旋钮：`GLDX_SLEEVEMARGIN`(0.07) / `GLDX_INPULL`(0.6) /
`GLDX_INMAX`(0.03) / `GLDX_NOYIELD=1`（关掉推布做 A/B）。

walk/run/attack/sit freeze 1.5 **单发逐条**各跑两次 `cmp` 差 0 字节（批量连跑会混入
GPU 末位抖动，按仓库规矩单发）。
`--on report` 的 crouch==crouchwalk 仍为 0、rig 20/20 不变。文件最大仍是 Setup.cpp 989 行。
全量细节见 `doc/developer/cloth-collision.md` §13。

**踩过的两个坑**（都在 PaletteStage 的注释里）：

* 改 `character.pose` 再蒙皮不还原 → 跨帧震荡，两次运行差 218 万字节；
* 蒙皮前推 palette → 用的是上一帧的 palette，推错输入。
