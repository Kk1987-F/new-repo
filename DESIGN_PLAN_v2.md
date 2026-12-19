# stratum-engine 设计与实施计划（修订版 v2）

| 项 | 值 |
| --- | --- |
| 状态 | 待评审（本文件是唯一计划基线，`目标.txt` 仅作需求来源） |
| 输入 | `目标.txt`（7 段需求，无验收口径） |
| 本版做了什么 | 按硬约束收敛：RHI 先行、GL 为 MVP 后端、Vulkan 降为 P2、串行里程碑、P0/P1/P2 三级验收可判定 |
| 代码状态 | 工区无代码；`§8` 的骨架即 Week 0 要落地的头文件 |
| 验证状态 | `§4` 的排序键与量化函数已用 float32 等价实现跑过验证（13 组顺序 / 9 个边界 / 200k 对单调性 / 反称与传递），结果见 §4.7 |

---

## 0. 五条裁决（先看这个）

1. **图形 API 主线**：MVP 是 **OpenGL 4.6（一个 IRHI backend）**，不是 Vulkan。Vulkan 移到 P2，判据是"上层零改动"。原文档"C++17 + Vulkan（可抽象出 RHI 层）"里的 RHI 从"可选抽象"升级为**不可协商的第一交付物**（Week 0，半天）。
2. **并行线**：原文档 7 段需求是并列展开的，本版把它们映射成一条**串行依赖链**：`RHI 契约 → GL 后端 → 混合渲染队列 → 编辑器 → Vulkan`。任何"先写渲染代码再抽 RHI"的路径被封死。
3. **验收口径**：每一级给三类判据：**画面/像素**、**结构数字**（draw call / pass / pipeline switch / 顶点数）、**构建期检查**（纯度 grep、NullBackend 编译与运行）。禁用"完成渲染模块"式表述。
4. **深度与排序**：只保留一套语义（`§4`）。排序键位域按约束冻结；**两个排序方向由 layer 的两个 bit 区分，depth 数值永不反转**，反转只发生在比较器内部（仅此一处）。
5. **P0 明文不做**：编辑器、物理、多线程（含 job system、异步资源加载、多线程命令录制）。这一条优先于原文档的任何功能清单。

---

## 1. 与 `目标.txt` 的冲突裁决

### 1.1 图形 API 主线（硬冲突）

| 原文 | 冲突 | 裁决 |
| --- | --- | --- |
| L5「C++17 + Vulkan（可抽象出 RHI 层，后续接 D3D12/Metal）」 | 与"先定 RHI 再写渲染代码"顺序相反；"抽象层"被写成事后选项 | RHI 是 Week 0 的唯一产物；**先有 IRHI，再有第一个 backend**。Vulkan 从"主 API"降为"第二个 backend"（P2） |
| L54「OpenGL 4.6（先用 GL 降低门槛）」 | 与 L5 互斥，且原文档同时要求两者 | 以 L54 为 MVP 事实，L5 的 Vulkan 顺延到 P2；**一个版本内只允许一条默认后端**，用 `--backend=` 切换 |
| L61「后续从 OpenGL 迁移到 Vulkan 的抽象层预留方式」 | "预留"意味着 MVP 里可以留 GL 形状的接口，这会直接导致 P2 不是迁移而是重写 | 改为"**按 Vulkan 的约束反向约束 P0 接口**"：pipeline 对象化、无散状态 setter、显式 buffer 上传（`WriteBuffer` 而非 `glBufferSubData`）、Shader 带 `encoding`（P0 出 GLSL 文本，P2 出 SPIR-V，头文件不动）。P2 的验收就是"头文件零 diff" |

**为什么 GL 先行不等于技术债**：风险不在"先用 GL"，而在"接口按 GL 的全局状态机建模"。`§3.1` 的 7 条不变式 + `§3.4` 的纯度检查把这条风险变成可执行的门禁。

### 1.2 多条线并行（流程冲突）

原文 7 段（总体架构 / 渲染管线 / ECS / 编辑器 / MVP 计划 / 可编译类 / 性能调试）被并列书写，读完无法判断先后。本版给出强制顺序与阻塞关系：

```
Week 0  RHI 契约 ──► P0 GL 后端 + 混合渲染 ──► P1 编辑器/场景 ──► P2 Vulkan/性能
          (gate G0)         (gate G3)              (gate G4)          (gate G5)
```

- **G0 未过不许写 `glGenBuffers` 级别的代码**（`§3.5` 判定）。
- 单人计划**严格串行**：G0 → G3 → G4 → G5，任一级未绿不开下一级。唯一允许的"并行"是**同一周内的两个不相关文件**，不是两条里程碑线；若将来有第二个人，P1 可在 G0 之后与 P0 收口并行（因为编辑器只依赖 `IRHI` + `SortKey` + `NullBackend`），但**不允许反过来**（渲染不能等编辑器）。
- 性能优化（原文 L73-81）与调试工具从 P0 就留口（`Stats`、`SetViewport`、layer 0xE0 调试层），但 GPU timer / 多线程 / 内存分配器全部 P2。

### 1.3 没有验收口径（质量冲突）

原文所有交付物都是名词短语（"模块划分图""完成渲染模块"），无法判断是否完成。本版每级固定四栏：**交付物（画面/数字）｜可判定判据｜回归门｜砍掉的影响**。判据必须满足：不需要评审人主观判断、不需要跑 CI 之外的硬件、失败时能打印具体数字。

### 1.4 深度与排序口径不一致（技术冲突）

原文要求"2D 元素可正确参与深度排序""屏幕空间 2D 如何绕过深度"，但没有规定：

- 3D 的 depth 是 clip-space z 还是 view-space 距离 —— 未定；
- 世界空间 2D 的 `transform.z` 与 3D depth 是否同一量纲 —— 未定；
- 不透明与透明两个方向如何共用一个 key —— 未定；
- 量化位宽、截断方向、NaN —— 未定。

后果是可预期的：3D 走投影后的非线性 z、2D 走线性世界 z、UI 又写 0，三者混在一个 24bit 字段里，遮挡关系随机错误。`§4` 冻结全部四项，并给出证明与单测表。

### 1.5 范围禁令（P0 边界）

| 原文档提到 | P0 | P1 | P2 |
| --- | --- | --- | --- |
| 编辑器（L41-49） | **禁** | 是 | 增强 |
| 物理 Jolt/Box2D（L12） | **禁** | **禁** | 可选，v1.0 不承诺 |
| 多线程 job system（L78） | **禁** | **禁** | 是 |
| 异步资源加载 / 热重载（L10） | **禁**（同步 + 引用计数） | 引用计数 | 异步 |
| 音频（L12） | **禁** | **禁** | 可选 |
| 后处理链（L27） | **禁** | 是 | 增强 |
| 多视口 / 分屏（L25） | **禁**（接口留 `Viewport`） | **禁** | 是 |
| 阴影 / 骨骼动画（L34） | **禁** | **禁** | 可选，v1.0 不承诺 |

---

## 2. 总体结构

```
                    ┌──────────────────────────────────────────┐
   上层（P0 全部）   │ app/main  render/Renderer  render/RenderQueue
                    │ render/SpriteBatch  render/Camera  scene/World
                    └───────────────┬──────────────────────────┘
                                    │ 只依赖：include/stratum/rhi/*.h
                                    │         include/stratum/render/*.h
                    ┌───────────────▼──────────────────────────┐
   RHI 契约（冻结）  │ IRHI（单一抽象基类）+ uint64 opaque Handle
                    │ sort_key.h（Depth/位域/比较器，唯一真相源）
                    └───────────────┬──────────────────────────┘
              ┌─────────────────────┴─────────────────────┐
   P0 后端     │ NullBackend（只打印/计数）   GLBackend（4.6 core）
              └───────────────────────────────────────────┘
   P2 后端                          VulkanBackend（零上层改动）
```

依赖规则（可机械检查，违反即 review 驳回）：

1. `include/stratum/rhi/**`、`include/stratum/render/**` 不得 `#include` 任何图形 API 头，不得出现 `GLuint/GLint/VkImage/VkBuffer/glXxx/vkXxx`。
2. `GLuint` 一类符号只允许出现在 `src/rhi/gl/*`（含 `gl_convert.cpp`）。
3. 上层不得 `dynamic_cast` 到具体 backend，只能通过 `CreateRHIBackend()` 拿 `std::unique_ptr<IRHI>`。
4. 所有 backend 必须能通过同一套 `tests/`（G0 用 NullBackend 跑，P2 用 Vulkan 复跑）。

---

## 3. Week 0：RHI 契约（半天，gate G0）

### 3.1 七条不变式

| # | 不变式 | 违反的典型症状 |
| --- | --- | --- |
| I1 | 头文件零 API 专有类型 | `#include <GL/gl.h>` 出现在 `irhi.h`，Vulkan 阶段要重写 |
| I2 | GPU 资源只能是 `uint64 Handle`，`0` = 无效；**不得以裸指针充当资源标识** | 上层缓存 `GLuint*`，换后端全崩 |
| I3 | 状态只存在于 `Pipeline` 对象（无 `SetDepthTest` 式散状态） | GL 演示风格接口，Vulkan 无法表达 |
| I4 | 工厂是唯一入口 `CreateRHIBackend(kind, desc)` | 各处 `#ifdef STRATUM_GL` |
| I5 | 单线程、单 CommandBuffer/帧（P0 明文） | 过早引入多线程录制 |
| I6 | 上传走 `WriteBuffer`（不暴露持久映射指针）；P0 无 `Map/Unmap` | 上层持锁写显存，Vulkan 阶段无对应物 |
| I7 | `ShaderDesc` 自带 `encoding`（`GLSL_Text` / `SPIRV`） | P2 加 SPIR-V 时改接口 |

关于 I2 的例外说明：`SwapchainDesc::nativeWindow` 是 OS 窗口句柄（`void*`），不是 GPU 资源；`TextureDesc::pixels`/`WriteBuffer` 的 `src` 是**一次性上传源**，backend 在调用返回后不再持有。这三处是 I2 允许的全部指针，且都不是"资源标识"。

### 3.2 句柄编码

接口只承诺"不透明、0 无效、不可解引用、不可算术"。backend 内部用：

```
bit 63..56 kind(8)  |  bit 55..0  index(40) + generation(16)
```

`kind` 取值 `Swapchain/Buffer/Texture/Sampler/Shader/Pipeline/CommandBuffer`。Debug 构建在每次使用句柄时校验 `kind`，把"把 texture 句柄传给 BindVertexBuffer"这类错误变成断言而不是花屏。**该编码不得泄漏到 `irhi.h`。**

### 3.3 接口：1 个抽象基类 + 句柄，而不是 7 个

Week 0 草图列了 `IDevice/ISwapchain/ICommandBuffer/IPipeline/IShaderModule/IBuffer/ITexture`，同时要求"句柄用 uint64 opaque handle，不用裸指针"。这两条放在一起是自相矛盾的：若资源已经是 `uint64`，再为它造一个 `IBuffer` 虚接口，等于同一实体两套表示（两套 ABI、两处生命周期、两次虚调用）。收敛结果：

- **`IRHI`（≡ IDevice）**：资源创建/销毁 + 帧边界 + 查询。`ISwapchain/IPipeline/IShaderModule/IBuffer/ITexture` 的语义保留为**句柄 kind**（I2 + 3.2 的校验）。
- **`ICommandBuffer` 语义合并进 `IRHI` 的录制方法**（以 `Handle cmd` 为第一参数），因为 P0 只有一个录制者；P2 若要多线程录制，再把它提升为独立接口——那时是把方法从 `IRHI` 搬走，不影响上层调用形态（`rhi.BindPipeline(cmd, p)` 可原位保留为 `cmd->BindPipeline(p)` 的薄包装）。**这是一个被记录在案的取舍，不是遗漏**（ADR-001）。

### 3.4 纯度检查（构建期可判定）

```powershell
# tools/check_rhi_purity.ps1 —— 返回非 0 即 gate 失败
$bad = Select-String -Path 'include/stratum/rhi/*.h','include/stratum/render/*.h' `
       -Pattern '\b(GLuint|GLint|GLenum|GLfloat|GLsizei|GLchar|VkImage|VkBuffer|VkDevice|VkPipeline|gl[A-Z]\w+|vk[A-Z]\w+)\b'
$inc = Select-String -Path 'include/stratum/rhi/*.h','include/stratum/render/*.h' `
       -Pattern '#include\s*[<"](GL|glad|glew|vulkan|volk)'
if ($bad -or $inc) { $bad; $inc; exit 1 } else { 'rhi purity: OK'; exit 0 }
```

判定：脚本退出码 0，且 `include/stratum/rhi/` 下所有头文件单独 `-fsyntax-only` 通过（只带 `<cstdint> <memory> <cstddef>`）。

### 3.5 NullBackend gate（本文件最重要的一条验收）

> 把 `GLBackend` 换成 `NullBackend`（只打印/计数）后，`Renderer / SpriteBatch / RenderQueue` 仍能编译通过。

本版把它加强到**运行期数字等价**，否则"能编译"只证明签名的形状对，不证明抽象是真的：

| 判据 | 阈值 |
| --- | --- |
| 编译 | `--backend=null` 与 `--backend=gl` 两套构建均 0 error 0 warning-as-error |
| 运行 | `--backend=null --frames=300` 退出码 0，stdout 每帧一行 `frame=… draws=… pipes=… verts=…` |
| 等价 | 同场景下 Null 与 GL 的 `draws / passes / pipelineSwitches / vertices` **四项完全相等** |
| 人工 | Null 运行时无 GPU 调用（用 `renderdoc` 或 `apitrace` 抓一帧，文件里 0 个 GL 调用） |

四项相等是"抽象层没有把渲染决策下推给 backend"的可执行证明：一旦有人在 `GLBackend` 里偷偷合批或丢 draw，数字立刻不等。

---

## 4. 深度与排序键规范（冻结，不可各模块自定）

### 4.1 depth 的唯一定义（三种来源）

符号约定：右手系，相机看向 `-Z`；`viewDepth = -viewPos.z > 0`。

| 来源 | depth 定义 | 归一化 | 是否写入深度缓冲 |
| --- | --- | --- | --- |
| 3D 不透明/透明 | `viewDepth`（view space 距离，不是 clip z） | `d01 = clamp((viewDepth - near) / (far - near), 0, 1)` | 不透明：测 + 写；透明：测、不写 |
| 世界空间 2D（billboard、地面贴花） | 先把它当 3D 物体做 view 变换，仍取 `viewDepth` | 同一公式、同一 `near/far`（来自 3D 相机） | 不透明贴花写、透明精灵不写 |
| 屏幕空间 2D / UI | 无 depth | 不归一化，`depth` 字段恒 `0` | 不测不写（pipeline 里 `depthTest=Always, depthWrite=false`） |

两条附注（避免歧义）：

- **世界空间 2D 若直接用 `transform.z` 编码深度**（例如固定正交相机下的横版场景），要求该图层的相机朝向固定，此时 `viewDepth ≡ transform.z`，仍套用同一个 `d01` 公式。**除这两种等价情形外，任何模块不得自行定义 depth。**
- **排序键里的 24bit depth ≠ 深度缓冲里的 24bit z**。前者是线性视距量化（排序用，均匀分辨率），后者是投影后的非线性 NDC z（硬件测试用）。禁止把排序键 depth 写进 `gl_FragDepth`。

### 4.2 `QuantizeDepth`：实现、单调性、边界

```cpp
// include/stratum/rhi/sort_key.h
inline constexpr std::uint32_t kDepthMax = 0xFFFFFFu;  // 24bit

// 单调非减、无溢出、无 UB。d01 越小 = 越近。
inline std::uint32_t QuantizeDepth(float d01) noexcept {
  if (!(d01 > 0.0f))  return 0u;         // 命中 d<=0、-0.0f、NaN（NaN 的任何比较都为 false）
  if (d01 >= 1.0f)    return kDepthMax;  // 命中 d>=1、+inf
  return static_cast<std::uint32_t>(d01 * 16777215.0f);  // d01<1 ⇒ 积 < 2^24，截断即 floor
}
```

与约束给的原式 `(uint32)(clamp(d01,0,1) * 0xFFFFFF)` 的差异及原因：`std::clamp` 对 NaN 原样返回，`NaN * 0xFFFFFF = NaN`，而后 `(uint32)NaN` 是 **UB**（x86 上常见结果是 `0x80000000`，既不是"最近"也不是"最远"，且会污染排序；不同编译器/优化级别下还可能不同）。本实现用两次比较把 `d ≤ 0 / NaN` 与 `d ≥ 1 / +inf` 全部短路，**在进入浮点乘法前消除所有非有限值与越界值**，剩余路径只有 `0 ≤ d < 1`，乘法与截断均安全。

三条性质：

1. **单调非减**：`d1 ≤ d2 ⇒ Q(d1) ≤ Q(d2)`。分段看：两个饱和分支返回常量（常量是单调的）；中间段 `t ↦ floor(t·16777215)` 是单调的复合。故不可能出现"近的物体被排到远的后面"。
2. **无溢出**：进入乘法时 `0 ≤ d01 < 1`，`d01 * 16777215 < 16777215`，`uint32` 装得下 24bit；`kDepthMax` 只在饱和分支返回。
3. **截断方向**：向 0 截断 = floor（因为操作数为非负）。量化误差恒为"把物体判得更近 ≤ 1 LSB"。不透明升序、透明降序都读同一个字段，因此**截断方向与两个排序方向同时一致**（约束 2 的注意项由此满足）。

边界实测（float32 语义，等价实现跑出）：

| 输入 | Q 输出 | 说明 |
| --- | --- | --- |
| `0.0f` | `0` | 近平面 |
| `1.0f` | `16777215` | 远平面，等于 `kDepthMax`，无溢出 |
| `NaN` | `0` | 策略：归"最近"；同时 `stats.nanDepth++`，Debug 下断点 |
| `-0.3f` | `0` | 相机背后，饱和到近 |
| `-0.0f` | `0` | 符号零不进入符号位问题 |
| `2.0f` | `16777215` | 超远平面，饱和 |
| `+inf` | `16777215` | 同上 |
| `1e-7f` | `1` | 最小非零输出 |
| `0.9999999f` | `16777213` | 比远平面小 2 LSB，符合预期（`float32` 下该值约 `0.99999988`） |

1 LSB ≈ `(far - near) / 2^24` 的视距，`near=0.1 / far=1000` 时约 `6e-5` 世界单位，排序精度不成问题。

### 4.3 位域布局（冻结）

```
bit  63        56 55        40 39            16 15        0
    ┌───────────┬─────────────┬───────────────┬───────────┐
    │ layer (8) │ material(16)│   depth (24)  │ index(16) │
    └───────────┴─────────────┴───────────────┴───────────┘
      高位 ─────────────────────────────────────► 低位
```

| 字段 | 位宽 | 语义 | 谁来写 |
| --- | --- | --- | --- |
| `layer` | 8 | 渲染层段，见下表；**同时编码 pass 类别与排序方向** | 提交方按图层的常量给，禁止算 |
| `material` | 16 | 管线/材质桶 id（pipeline cache 插入序号；2D 时为图集 id）。**不是指针、不是哈希** | PipelineCache / 图集登记处 |
| `depth` | 24 | `QuantizeDepth(d01)`，语义恒为"越近越小" | 唯一入口 `SortKey::Build` |
| `index` | 16 | 帧内提交序号，用于打破平局 | **`RenderQueue` 自动分配，调用方不得指定** |

layer 分配表（**这张表也是冻结的**，新增内容只能进已声明的空档）：

| 层段 | 名称 | depth 参与排序 | 深度测试 | 深度写 | 排序方向 |
| --- | --- | --- | --- | --- | --- |
| `0x00–0x2F` | Opaque3D | 是 | 开 | 开 | 近 → 远 |
| `0x30–0x3F` | OpaqueWorld2D（贴花） | 是 | 开 | 开 | 近 → 远 |
| `0x40–0x5F` | Transparent3D（含 0x5E 调试线） | 是 | 开 | 关 | 远 → 近 |
| `0x60–0x7F` | TransparentWorld2D（精灵/billboard） | 是 | 开 | 关 | 远 → 近 |
| `0x80–0xAF` | Screen2D（HUD 图形） | 否（恒 0） | 关 | 关 | layer → material → index |
| `0xB0–0xDF` | UI（文字/面板） | 否（恒 0） | 关 | 关 | 同上 |
| `0xE0–0xFF` | Overlay（调试浮层/控制台） | 否（恒 0） | 关 | 关 | 同上 |

bit 语义（这是"用 layer 位区分两类"的确切形式）：

- `bit7 = 1` ⇒ 屏幕空间，**depth 字段不参与比较**；
- `bit7 = 0, bit6 = 0` ⇒ 不透明，depth 升序；
- `bit7 = 0, bit6 = 1` ⇒ 透明，depth 降序。

作者契约：**同一 pass 内要做正确深度排序，就必须使用同一个 layer 值**；跨 layer 时 layer 优先（用于强制分层，例如"雨幕永远在水面之上"）。这是有意牺牲的自由度，换来"排序结果可预测"。

### 4.4 两个排序方向如何在同一个 key 内表达

```cpp
struct SortKey {
  std::uint64_t bits = 0;
  static SortKey Build(std::uint8_t layer, std::uint16_t material,
                       std::uint32_t depth24, std::uint16_t index) noexcept {
    return SortKey{ (std::uint64_t(layer) << 56) | (std::uint64_t(material) << 40) |
                    (std::uint64_t(depth24 & kDepthMax) << 16) | std::uint64_t(index) };
  }
  std::uint8_t  layer()    const noexcept { return std::uint8_t(bits >> 56); }
  std::uint16_t material() const noexcept { return std::uint16_t((bits >> 40) & 0xFFFFu); }
  std::uint32_t depth()    const noexcept { return std::uint32_t((bits >> 16) & kDepthMax); }
  std::uint16_t index()    const noexcept { return std::uint16_t(bits & 0xFFFFu); }
  std::uint8_t  cls()      const noexcept { return std::uint8_t(layer() >> 6); }  // 0 不透明 / 1 透明 / 2,3 屏幕
};

// 唯一合法比较器。除本函数外，任何地方不得对 depth 做 1-d01 或 0xFFFFFF-d 之类的反转。
inline bool KeyLess(const SortKey& a, const SortKey& b) noexcept {
  if (a.layer() != b.layer()) return a.layer() < b.layer();
  switch (a.cls()) {
    case 0:                                                   // 不透明：近 → 远
      if (a.depth() != b.depth())       return a.depth() < b.depth();
      if (a.material() != b.material()) return a.material() < b.material();
      break;
    case 1:                                                   // 透明：远 → 近
      if (a.depth() != b.depth())       return a.depth() > b.depth();
      if (a.material() != b.material()) return a.material() < b.material();
      break;
    default:                                                  // 屏幕空间：忽略 depth
      if (a.material() != b.material()) return a.material() < b.material();
      break;
  }
  return a.index() < b.index();                               // 平局 → 提交顺序
}
```

**为什么不是"一条 `uint64` 升序比较"**：位布局中 `material` 高于 `depth`，直接比较 `bits` 等价于"material 优先"。对透明物体这是错的——不同材质、不同深度的半透明片会按材质 id 顺序混合，等于随机穿帮。用实测反例（§4.7 同一组数据）：

```
raw bits 升序： D → A → C → B → E → G → F → H → I → J → L → K → M   ✗ (G 在 F 前：近的透明画在远的后面)
契约顺序    ： A → D → C → B → E → F → G → H → I → J → K → L → M   ✓ (F 远先画，G 近后画)
```

同一份实测还显示：UI 段的 `K(0.9)` 与 `L(0.1)` 在 raw bits 下被 depth 排成 `L → K`，而契约要求忽略 depth、按 index 排 `K → L`。

两条补救路线与裁决：

| 路线 | 做法 | 问题 |
| --- | --- | --- |
| A | 透明物体打包时把 depth 取反（`0xFFFFFF - d`） | 违反"不靠 depth 反转"；且反转点散落到提交方，正是要禁止的 |
| B（采纳） | **数据里 depth 永远是"近=小"**，方向差异只由 `layer` 的 bit6 在 `KeyLess` 内决定 | 失去"单条 int 比较"的微优化（一次 switch，可忽略） |

结论：**布局冻结是存储契约，`KeyLess` 是排序契约**。两者分离后，`material` 处于高位不影响正确性（它只作第三优先级与平局位）。这条取舍记入 ADR-004；P2 若要做 Vulkan 侧 GPU 排序，`KeyLess` 就是 CPU 参考实现。

### 4.5 唯一性证明

**命题**：任意两个物体的相对顺序只由它们的 key 决定，与提交顺序、容器实现、编译器无关。

定义映射 `φ(K) = (L, ρ_c(D), M, I)`，其中 `c = L >> 6`，`ρ_0(d)=d`、`ρ_1(d)=0xFFFFFF-d`、`ρ_2=ρ_3≡0`。

1. `c` 是 `L` 的函数，故任何一次比较里取到的 `ρ` 只由该 key 自己的 `L` 决定，不依赖对手方。
2. `L1 ≠ L2`：`KeyLess` 第一行即定序，与 `M/D/I` 无关。
3. `L1 = L2`：`c` 相同 ⇒ 退化为 `(ρ_c(D), M, I)` 上的字典序；每个分量都是整数全序（或其反序），字典序在分量全序上仍是全序。
4. 传递性：按 `L` 把 key 空间分块，每块内是一个固定 profile 的全序；跨块由 `L` 决定，与块内序一致。分块全序的并仍是全序，故 `KeyLess` 是**严格弱序（实为全序）**。
5. 等价类（`c ∈ {0,1}`）：`φ` 相等 ⇔ 四字段全同 ⇔ `bits` 相同。此时用 `std::stable_sort`，顺序 = 提交顺序（`index` 已编码提交序，双重保证）。
6. 等价类（`c ∈ {2,3}`，屏幕空间）：`ρ≡0` 使 `D` 不参与比较，等价类为 `(L,M,I)` 相同的集合。这是**规范**而非漏洞：契约要求屏幕空间对象的 `depth` 恒填 0，`RenderQueue` 对 `layer≥0x80 且 depth≠0` 计数 `stats.screenDepthViolation`，非 0 即测试失败。

### 4.6 退化与溢出策略

| 情形 | 策略 |
| --- | --- |
| 单帧提交 > 65535 | `index` **饱和在 `0xFFFF`**，`stats.indexSaturated++`；后续命令彼此平局，由 `std::stable_sort` 退回提交顺序。**不允许回绕**（回绕会让后提交的命令插到前面） |
| 两个物体四字段全同 | 稳定排序保持提交顺序；不视为错误（例如同一图集同一深度的两个精灵） |
| layer 落在未定义空档 | 断言失败（Debug）；Release 按数值顺序正常排，`stats.unknownLayer++` |
| `d01` 为 NaN | 归 0 + `stats.nanDepth++`，Debug 断点 |
| `material` 超 65535 | 断言失败；PipelineCache 在插入第 65535 个管线前必须报错（P0 实际 < 64） |

### 4.7 单元测试用例表（13 组）

> 本节顺序与边界值是用 numpy `float32` 复刻 C++ 语义跑出来的（截断用 `int()`、NaN 用两次比较短路），只用于**验证设计自洽**；入仓的正式判据是 `tests/test_sort_key.cpp`。

场景构造（`material` 编号故意设置成"与期望顺序相反"，用于区分"depth 优先"和"material 优先"。单测直接构造 key，`index` 显式给定，不经过 `RenderQueue`）：

| # | 名称 | layer | material | d01 | index | depth24 | bits |
| --- | --- | --- | --- | --- | --- | --- | --- |
| A | o3d_crate_near | 0x00 | 3 | 0.10 | 0 | 1677721 | `0x0000031999990000` |
| B | o3d_wall_far | 0x00 | 9 | 0.90 | 1 | 15099493 | `0x000009E666650001` |
| C | o3d_wall_mid | 0x00 | 9 | 0.50 | 2 | 8388607 | `0x0000097FFFFF0002` |
| D | o3d_props_mid | 0x00 | 2 | 0.50 | 12 | 8388607 | `0x0000027FFFFF000C` |
| E | o2d_decal_world | 0x30 | 4 | 0.30 | 3 | 5033164 | `0x3000044CCCCC0003` |
| F | t3d_glass_far | 0x40 | 5 | 0.80 | 4 | 13421772 | `0x400005CCCCCC0004` |
| G | t3d_glass_near | 0x40 | 1 | 0.20 | 5 | 3355443 | `0x4000013333330005` |
| H | dbg_3d_lines | 0x5E | 0 | 0.60 | 7 | 10066329 | `0x5E00009999990007` |
| I | spr_billboard | 0x60 | 0 | 0.40 | 6 | 6710886 | `0x6000006666660006` |
| J | hud_sprite | 0x90 | 0 | 0.00 | 8 | 0 | `0x9000000000000008` |
| K | ui_panel | 0xB0 | 0 | 0.90 | 9 | 15099493 | `0xB00000E666650009` |
| L | ui_text | 0xB0 | 0 | 0.10 | 10 | 1677721 | `0xB00000199999000A` |
| M | ui_tooltip | 0xE0 | 0 | 0.00 | 11 | 0 | `0xE00000000000000B` |

期望顺序与它验证的规则：

| 期望序 | 物体 | 该组验证什么 |
| --- | --- | --- |
| 1 | A | 不透明近者先（front-to-back） |
| 2 | D | **同一 depth 下 material 小者先**（D:2 先于 C:9），证明 `material` 确为平局位 |
| 3 | C | 同上 |
| 4 | B | 不透明远者后 |
| 5 | E | 世界空间 2D 走 layer，排在 3D 不透明之后 |
| 6 | F | **透明远者先**（F:0.80 先于 G:0.20），且 F 的 material 5 > G 的 1 —— 若按 material 排就会错 |
| 7 | G | 透明近者后 |
| 8 | H | 透明段内的调试层在普通透明之后 |
| 9 | I | 世界空间透明精灵层 |
| 10 | J | 屏幕空间层开始，depth 被忽略 |
| 11 | K | **UI 中 depth 0.9 先于 depth 0.1**，因屏幕空间不看 depth，只看 index |
| 12 | L | 同上，index 更大者后 |
| 13 | M | 最高 overlay 层最后 |

断言写法：`EXPECT_EQ(FlushOrder(), Expected)`，一次失败打印整张表（含 `bits`），便于定位是哪个字段的规则被破坏。

配套测试：

| 测试 | 方法 | 门槛 |
| --- | --- | --- |
| 单调性 | 200k 组随机 `(d1,d2)`（含 `[-0.2,1.2]` 越界值），检查 `d1<d2 ⇒ Q(d1)≤Q(d2)` 且 `d1==d2 ⇒ Q(d1)==Q(d2)` | 违例数 = 0（实测 0/200000） |
| 边界 | §4.2 的 9 个输入 | 全部相等 |
| 值域 | 随机 1e6 个输入 | `max ≤ 0xFFFFFF`，且不出现 `0x80000000` |
| 反对称/传递 | 200 个随机 key 全比较 + 20000 组三元组 | `anti == true, trans == true`（实测 true/true） |
| 稳定性 | 100 个 key 全同、乱序提交 | 输出顺序 == 提交顺序 |
| 溢出 | 单帧提交 70000 次 | `indexSaturated ≥ 1`、总 draw 数 = 70000（无丢失）、前 65535 条严格按 index 升序 |

### 4.8 合批与排序的交互（draw call 预算的来源）

`SpriteBatch` 保序：按 Flush 后的顺序写入顶点。于是：

- **单图集**：所有精灵 `material` 相同 ⇒ 排序后天然相邻 ⇒ **1 个 draw call**，顶点顺序仍是 back-to-front，混合正确。**因此"2D 合批"与"透明度正确排序"在单图集下不冲突**，这是 P0 的 draw call 预算能压到个位数的基础。
- **多图集**：draw call = 排好序后 `material` 的**连续段数**（run 数），不是图集总数。预算按 run 数验收。
- 禁止的捷径：为减少 run 把 `material` 提到 `depth` 之前排序（P2 之后也只允许在**不透明段**这么做）。

---

## 5. 渲染管线与帧调度

### 5.1 帧顺序（P0 实况）

```
Poll(input) → dt
→ World.Update(dt)                 // ECS：Transform 脏标记 + 拓扑序批量更新世界矩阵（P0 无物理/无动画）
→ FrustumCull(3D AABB)             // 2D 不剔除
→ RenderQueue.BeginFrame()
→ Scene.Extract(queue)             // 3D：不透明 → layer 0x00..；透明 → 0x40..
→ Sprites.ExtractWorld(queue)      // 世界 2D → 0x30 / 0x60，按 §4.1 算 depth
→ Sprites.ExtractScreen(queue)     // HUD/UI → 0x90 / 0xB0 / 0xE0，depth 填 0
→ cmd = rhi.BeginFrame()
→ rhi.BeginRenderPass(cmd, mainPass)      // 单 RP：color + depth，clear
→ queue.Flush(*rhi, cmd, stats)            // stable_sort → 按 pipeline/buffer 变化剪枝 → DrawIndexed（同时计数）
→ rhi.EndRenderPass(cmd)
→ rhi.EndFrame(cmd)                       // 提交 + Present
→ printer.Tick(stats, dt)（1s 一次）
```

P1 增量：在 `World.Update` 外增加固定步长累加器 `while (acc >= kFixedDt) { FixedUpdate(kFixedDt); acc -= kFixedDt; }`，渲染用 `alpha = acc / kFixedDt` 插值 Transform（此时仍无物理，只是把调度骨架立好）。P2 才把物理挂到 `FixedUpdate`。

P0 明文：单线程、单 command buffer、单 RenderPass、同步资源加载。

### 5.2 RenderPass 组织

| 阶段 | P0 | P1 | 理由 |
| --- | --- | --- | --- |
| Shadow | 无 | 无 | 不在 P1 范围 |
| Main（3D + 世界 2D） | 有，clear color+depth | 改为 HDR 目标 | 三类物体共享同一 color/depth，depth 状态在 `Pipeline` 里，不需要拆 pass |
| Post | 无 | 有（`--post=on/off`） | 需要独立 target + 全屏三角形 |
| Screen/UI | **合在 Main 里**（layer ≥ 0x80，`depthTest=Always, depthWrite=false`） | P1 起移到 Post 之后 | 关键点：UI 必须**不受 tonemap/后处理影响**，所以 P1 的 Main 之后、UI 之前插 Post |

**为什么 P0 只需要一个 RenderPass**：类切换（不透明 → 透明 → 屏幕）在 P0 表现为 `Pipeline` 切换（depth test/write、blend 都在 pipeline 里），不改变 attachment，因此不需要新的 pass。Vulkan 侧同构（`VkPipeline` 承载这些状态），这条决定让 P2 的迁移不含 pass 重排。

### 5.3 后处理与 2D 的顺序（原文 L27 的答案）

层段已经把这个顺序编码进去了：**世界空间 2D 属于"世界"（HDR 之前），屏幕空间 2D/UI 属于"屏幕"（LDR 之后）**。所以后处理链只需插在 `0x7F` 和 `0x80` 之间，任何"2D 该不该被 tonemap"的争论都退化为"这个元素该用哪个 layer"。P0 不实现后处理，但这个分界从 P0 就成立。

### 5.4 相机体系

| 相机 | view | projection | 用于 |
| --- | --- | --- | --- |
| `Camera3D` | `lookAt(eye, target, up)` | `perspective(fovY, aspect, near, far)` | 3D + 世界空间 2D（同一 VP，`near/far` 同时供 `§4.1` 归一化） |
| `Camera2D` | 跟随 3D：`view2D = view3D`（世界空间 2D 直接复用 3D 相机） | — | 世界空间 2D |
| `Camera2D`（屏幕） | `identity` | `ortho(0, w, h, 0, -1, 1)`（y 向下，与 UI 坐标一致） | HUD/UI |

多视口/分屏：P2，`SetViewport` 与 `Viewport` 已在接口里，P1 不用。

"2D 相机跟随 3D 世界坐标"（原文 L25）的确切做法：P0 不需要（世界空间 2D 直接复用 3D 相机）。P1 若做 2.5D 侧视关卡，用**反解 pan**：每帧把锚点世界坐标经 3D VP 投到屏幕比例 `(u,v)`，再调整正交相机的 `pan`，使该锚点落在固定屏幕比例（如 `u=0.5, v=0.35`）；正交投影的 `scale` 由 3D 相机到锚点的距离按 `1/z` 换算，从而"2D 视角随 3D 相机推进而缩放"。这样 2D 与 3D 只共享一个真相源（3D 相机），不存在两套相机互相同步的问题。

---

## 6. P0 / P1 / P2 计划

### 6.1 P0（Week 1–4）：GL 后端 + 混合渲染最小闭环

**交付物（能跑出什么画面 / 什么数字）**

- 一个 1280×720 单窗口（GLFW），`--backend=gl|null`、`--scene=assets/scene01.json` 两个开关。
- 同一帧内：1 个 glTF 网格（≥5,000 三角形、2 个材质）+ 1 盏方向光（Lambert + Blinn-Phong 高光）+ 256 个世界空间精灵（1 张图集）+ 64 个字符 HUD（stb_truetype 生成的 1 张字体图集）。
- WASD + 鼠标视角的 free-fly 相机，`Ctrl` 加速。
- 深度关系正确：网格挡住它后面的世界精灵；HUD 永远在最前。
- 左上角统计浮层（layer 0xE0）：`draws / pipes / verts / queue items / sort us`。
- `tests/` 全绿：`test_sort_key`（13 组 + 9 个边界 + 单调性 + 反对称/传递）、`test_render_queue`（稳定性 + 溢出）。

**可判定验收（gate G3）**

| # | 判据 | 阈值 / 判定方式 |
| --- | --- | --- |
| A1 | 纯度 | `tools/check_rhi_purity.ps1` 退出码 0 |
| A2 | NullBackend 构建 | `--backend=null` 0 error（warning 也按 error 处理） |
| A3 | NullBackend 运行 | `--frames=300` 退出码 0，且每帧打印四个数字 |
| A4 | **抽象等价** | Null 与 GL 的 `draws/passes/pipelineSwitches/vertices` 四项**完全相等** |
| A5 | 排序 | 13 组期望顺序一次全绿 |
| A6 | 量化 | 9 个边界 + 200k 对单调性 0 违例，输出 `< 2^24` |
| A7 | **draw call** | 当前场景 ≤ 16/帧（预期 ≈5–6：2 网格材质 + 1 世界精灵 + 1 HUD + 1 统计浮层）；硬上限 48 |
| A8 | **pipeline 切换** | ≤ 16/帧 |
| A9 | 顶点量 | ≤ 300k/帧 |
| A10 | 画面 | 与仓库内参考 PNG（同机同分辨率）逐像素差（容差 ±2/255）的差异像素 ≤ 0.5% |
| A11 | 深度正确性 | 参考帧中"网格遮挡精灵"区域的像素通过率 ≥ 99.5%（属于 A10 的专项子集） |
| A12 | 无 GL 泄漏 | `src/rhi/gl/` 之外 `grep -r "gl[A-Z]" src include` 为空（注释除外） |

帧时间只作**软目标**（1080p ≤ 8.3ms @ GTX1050 级），不进 gate —— 避免 CI 机器差异导致假失败。

**周表**

| 周 | 内容 | 周末必须能演示 |
| --- | --- | --- |
| W0（半天） | `irhi.h`/`types.h`/`sort_key.h` + `NullBackend` + 纯度脚本 + sort 单测 | `--backend=null` 打印 300 帧统计；A1/A2/A3/A5/A6 绿 |
| W1 | GL 后端全量（swapchain/buffer/texture/sampler/shader/pipeline/draw）+ 窗口 + 清屏三角形 | 屏幕上一个三角形，`draws=1` |
| W2 | `Mesh` + glTF 单文件 + 深度缓冲 + `Camera3D` + WASD + Lambert/Blinn 光照 | 可漫游的 3D 模型，遮挡正确 |
| W3 | `SpriteBatch`（动态 VBO 环形 + 图集 + 旋转缩放 tint）+ 世界 2D + 字体图集 HUD + `RenderQueue` 合批 + 统计浮层 | **同屏 3D + 2D + HUD，顺序正确** |
| W4 | 收口：视锥剔除、`stats.screenDepthViolation` 归零、参考帧、A4 等价性、RHI 头**冻签** | A1–A12 全绿，打 tag `p0` |

**砍掉影响**：P0 不可砍。P0 内部压缩顺序（仅当时间不够时）：① 精灵 256 → 64；② Blinn-Phong → Lambert；③ glTF 多材质 → 单材质；④ HUD 只留 ASCII 36 字符。**永不砍**：RHI 契约、NullBackend、`sort_key.h`、单测、A4。因为它们是 P1/P2 的编译依赖，砍了等于把地基挖掉。

### 6.2 P1（Week 5–6）：编辑器 + 场景 + 后处理

**交付物**

- ImGui（docking）编辑器：Hierarchy / Inspector / Scene View / Game View / Console+Stats 五个面板。
- 选中联动：Hierarchy 点选 → Inspector 自动生成属性（手写注册表，不引 entt meta）。
- 拖 Inspector 改 Transform → Scene View 实时移动。
- JSON 场景序列化：`Save / Load / 预制体实例化`。
- 50 个实体（混合 3D 网格与精灵）+ 3 盏灯。
- 后处理：bright-pass → tonemap → FXAA，`--post=on/off`。
- 固定步长累加器 + 渲染插值（消费者：相机跟随与占位系统；物理 P2 才接入，此处只立调度骨架）。

**可判定验收（gate G4）**

| # | 判据 | 阈值 |
| --- | --- | --- |
| B1 | 回归 | 用 P0 场景（`assets/scene01.json`）复跑 A1–A12，全部仍绿（RHI 冻结不被破坏） |
| B2 | 序列化 round-trip | `Save(A) → Load → Save(B)`，`A` 与 `B` 文本逐字节相等 |
| B3 | 编辑器编辑生效 | 改 `position.x += 1` 后，该实体世界矩阵元素变化 ≥ 1e-3，且当帧 `draws` 不变 |
| B4 | draw call | 50 实体 + 3 灯 ≤ 64/帧；pipeline 切换 ≤ 8/帧 |
| B5 | 后处理可判定 | `--post=on` 时 255 饱和像素占比 ≤ 0.2%；`--post=off` 时 ≥ 5%（证明 tonemap 真的在工作） |
| B6 | 五面板 | 五个面板均可停靠、可关闭、重启后布局从 `imgui.ini` 恢复（文件存在且含 5 个窗口名） |
| B7 | 无悬空引用 | 删除实体后当帧 `draws` 减少对应数量，无 assert |

**砍掉影响**：砍掉 P1 → P0 仍是自洽可跑的引擎（场景由 JSON + 命令行加载），**P0 的 12 条验收不依赖编辑器**。这是刻意的设计：编辑器是加速器，不是 MVP 的一部分。

### 6.3 P2（Week 7–8）：Vulkan 后端 + 性能/调试

**交付物**

- `VulkanBackend : IRHI`（Vulkan 1.2，单队列，`tools/build_spirv.ps1` 生成 SPIR-V，仓库不存二进制）。
- `--backend=vulkan` 跑同一场景。
- GPU timer query（GL）/ timestamp（VK）统计各阶段。
- 1000 精灵性能档（单图集）。
- 调试绘制：线框、AABB、2D 碰撞形状预留（无物理，仅绘制接口）。

**可判定验收（gate G5）**

| # | 判据 | 阈值 |
| --- | --- | --- |
| C1 | **上层零改动** | `git diff --stat p1..p2 -- include/stratum/render src/render include/stratum/rhi` 输出为空 |
| C2 | 数字等价 | VK 与 GL 的 `draws/passes/pipelineSwitches/vertices` 四项完全相等 |
| C3 | 像素等价 | 参考帧 SSIM ≥ 0.995，且过曝/欠曝像素比例差 ≤ 0.2% |
| C4 | Null 门 | `--backend=null` 仍全绿（A2–A4） |
| C5 | 合批 | 1000 精灵单图集 draw ≤ 4/帧 |
| C6 | 无并发违规 | 单线程：`src/` 下无 `std::thread` / `std::async` / `job::` 调用（`grep` 为空） |

**砍掉影响**：砍掉 P2 → P1 是完整可用的 GL 引擎；**不影响任何既有交付**。P2 的价值是"证明抽象成立"，而不是功能。

### 6.4 三级依赖与"不影响下一级启动"的确切含义

```
G0 产物（irhi.h / sort_key.h / NullBackend / 单测）──编译依赖──► P1、P2
G3 产物（GL 后端 + 混合渲染 + 参考帧 + A4 等价性）──验证方法──► P2 的 C2/C3 直接复用
```

- 砍 P2：P1 不受影响。
- 砍 P1：P0 不受影响（P0 自带 JSON 场景加载与命令行开关）。
- 砍 P0 内部功能：只能按 §6.1 的 ①②③④ 顺序降级，**G0 与 A4 不能降级**，因为 P1/P2 都要编译它们。

---

## 7. 目录结构与文件职责（P0）

```
stratum-engine/
  CMakeLists.txt                  C++17，-Wall -Werror；三目标：stratum_core / stratum_gl / tests
  cmake/Dependencies.cmake        FetchContent 锁定 tag：glfw/glm/stb/entt/spdlog
  docs/DESIGN_PLAN_v2.md          本文件
  include/stratum/
    rhi/types.h                   句柄、枚举、Desc、Caps、Stats（零平台类型）
    rhi/irhi.h                    IRHI 纯虚 + CreateRHIBackend（零平台类型）
    rhi/sort_key.h                QuantizeDepth / SortKey / KeyLess（唯一排序真相源）
    render/render_queue.h         Submit/Flush、index 分配、溢出策略、DrawCmd
    render/sprite_batch.h         动态顶点环形缓冲、按图集切批、旋转缩放 tint
    render/renderer.h             持有 IRHI，负责 pass/pipeline cache/viewport
    render/camera.h               Camera3D / Camera2D（view / projection）
    render/render_stats.h         StatsPrinter：对 rhi::Stats 做 1s 窗口打印与清零（Null/GL/VK 共用）
    scene/world.h                 entt::registry 封装 + 系统注册顺序
    scene/components.h            Transform / MeshRenderer / SpriteRenderer / Camera / Light
    asset/mesh.h                  顶点格式（pos/normal/uv）、索引、AABB
    asset/texture.h               引用计数句柄 + 图集索引
    asset/font_atlas.h            字形 UV 布局
  src/
    rhi/null/null_backend.cpp     全部方法 = 计数/打印；BeginFrame 返回伪 cmd 句柄
    rhi/gl/gl_backend.cpp         GL 4.6 core 实现（唯一允许 GL 符号处）
    rhi/gl/gl_private.h           GLuint 等类型的私有封装，不 include 出 rhi/gl
    rhi/gl/gl_convert.cpp         枚举转换（CompareOp→GLenum 等）
    rhi/factory.cpp               CreateRHIBackend 的 switch（唯一后端分派点）
    render/render_queue.cpp       stable_sort + 状态剪枝 + 统计
    render/sprite_batch.cpp       四边形展开、环形偏移、纹理切换 flush
    render/renderer.cpp           pass 组织、pipeline cache（material id 分配）
    scene/world.cpp               Transform 脏标记 + 拓扑序更新
    asset/gltf_loader.cpp         glTF 2.0 单文件：mesh + 材质 + 贴图（P0 单场景）
    asset/texture_loader.cpp      stb_image + 引用计数 + 图集登记
    asset/font_atlas.cpp          stb_truetype 烘焙 ASCII 到单张图集
    platform/window.cpp           GLFW 封装，只暴露 nativeWindow void*
    app/main.cpp                  参数解析 + 主循环 + 统计打印
  tests/test_sort_key.cpp         §4.7 全部用例
  tests/test_render_queue.cpp     稳定性、溢出、状态剪枝计数
  tools/check_rhi_purity.ps1      纯度 gate
  tools/img_diff.py               A10/A11/C3 的像素差与 SSIM 判定（numpy）
  tools/build_spirv.ps1           P2 才用
  assets/scene01.json             P0 场景（A11 参考帧的输入）
  assets/ref/p0_1280x720.png      参考帧
```

---

## 8. 关键代码骨架（Week 0 落地物）

### 8.1 `include/stratum/rhi/types.h`

```cpp
#pragma once
#include <cstdint>
#include <cstddef>

namespace stratum::rhi {

using Handle = std::uint64_t;
inline constexpr Handle kInvalidHandle = 0;

enum class BackendKind : std::uint8_t { Null, OpenGL, Vulkan };
enum class HandleKind : std::uint8_t { Swapchain = 1, Buffer, Texture, Sampler, Shader, Pipeline, CommandBuffer };

enum class BufferUsage : std::uint8_t { Vertex, Index, Uniform };
enum class MemoryUsage : std::uint8_t { GpuOnly, CpuVisible };
enum class TextureFormat : std::uint8_t { RGBA8_UNorm, RGBA8_sRGB, R8_UNorm, D24S8 };
enum class CompareOp : std::uint8_t { Never, Less, LEqual, Greater, GEqual, Always };
enum class BlendMode : std::uint8_t { Opaque, Alpha };
enum class CullMode : std::uint8_t { None, Back, Front };
enum class Topology : std::uint8_t { TriangleList, LineList };
enum class ShaderStage : std::uint8_t { Vertex, Fragment };
enum class ShaderEncoding : std::uint8_t { GLSL_Text, SPIRV };   // P0 只产 GLSL_Text；P2 加 SPIRV，头文件不变

struct Extent2D { std::uint32_t width = 0, height = 0; };

struct BufferDesc {
  std::uint64_t size = 0;
  BufferUsage usage = BufferUsage::Vertex;
  MemoryUsage memory = MemoryUsage::CpuVisible;   // 动态顶点：CpuVisible + WriteBuffer
  const char* debugName = nullptr;
};

struct TextureDesc {
  Extent2D size{};
  TextureFormat format = TextureFormat::RGBA8_sRGB;
  const void* pixels = nullptr;                   // 一次性上传源，backend 不持有
  const char* debugName = nullptr;
};

struct SamplerDesc { bool linear = true; bool repeat = false; };

struct ShaderDesc {
  ShaderStage stage = ShaderStage::Vertex;
  ShaderEncoding encoding = ShaderEncoding::GLSL_Text;
  const void* code = nullptr;
  std::uint64_t codeSize = 0;
  const char* debugName = nullptr;
};

struct VertexAttribute { std::uint8_t location = 0, components = 0; bool normalized = false; std::uint32_t byteOffset = 0; };
struct VertexLayout { std::uint32_t stride = 0; std::uint8_t count = 0; VertexAttribute attrs[8]{}; };

struct PipelineDesc {
  Handle vertexShader = kInvalidHandle;
  Handle fragmentShader = kInvalidHandle;
  VertexLayout layout{};
  CompareOp depthTest = CompareOp::Less;
  bool depthWrite = true;
  BlendMode blend = BlendMode::Opaque;
  CullMode cull = CullMode::Back;
  Topology topology = Topology::TriangleList;
  const char* debugName = nullptr;
};

struct SwapchainDesc { void* nativeWindow = nullptr; Extent2D size{}; bool vsync = true; };
struct Viewport { float x = 0, y = 0, width = 0, height = 0, minDepth = 0.0f, maxDepth = 1.0f; };

struct RenderPassDesc {
  Handle colorTarget = kInvalidHandle;
  bool clearColor = true;
  float clearColorValue[4] = {0.08f, 0.09f, 0.11f, 1.0f};
  bool depthEnabled = true;
  bool clearDepth = true;
  float clearDepthValue = 1.0f;
};

struct DrawIndexedDesc {
  Handle indexBuffer = kInvalidHandle;
  std::uint64_t indexCount = 0;
  std::uint64_t firstIndex = 0;
  std::int32_t vertexOffset = 0;
};

struct Caps { std::uint32_t maxTextureSize = 0; std::uint32_t maxDrawBuffers = 1; };
struct Stats {
  std::uint32_t draws = 0, passes = 0, pipelineSwitches = 0, bufferBinds = 0;
  std::uint32_t queueItems = 0, indexSaturated = 0, unknownLayer = 0, nanDepth = 0, screenDepthViolation = 0;
  std::uint64_t vertices = 0;
};

} // namespace stratum::rhi
```

### 8.2 `include/stratum/rhi/irhi.h`

```cpp
#pragma once
#include <memory>
#include "stratum/rhi/types.h"

namespace stratum::rhi {

class IRHI {
 public:
  virtual ~IRHI() = default;

  virtual BackendKind Kind() const = 0;
  virtual const Caps&  GetCaps() const = 0;
  virtual const Stats& GetStats() const = 0;

  virtual Handle GetBackBuffer() const = 0;                       // 当前帧颜色目标

  virtual Handle CreateBuffer(const BufferDesc&) = 0;
  virtual void   WriteBuffer(Handle buffer, std::uint64_t offset, const void* src, std::uint64_t bytes) = 0;
  virtual Handle CreateTexture(const TextureDesc&) = 0;
  virtual Handle CreateSampler(const SamplerDesc&) = 0;
  virtual Handle CreateShader(const ShaderDesc&) = 0;
  virtual Handle CreatePipeline(const PipelineDesc&) = 0;
  virtual void   Destroy(Handle) = 0;

  virtual Handle BeginFrame() = 0;
  virtual void   BeginRenderPass(Handle cmd, const RenderPassDesc&) = 0;
  virtual void   SetViewport(Handle cmd, const Viewport&) = 0;
  virtual void   BindPipeline(Handle cmd, Handle pipeline) = 0;
  virtual void   BindVertexBuffer(Handle cmd, Handle buffer) = 0;
  virtual void   BindTexture(Handle cmd, Handle texture, Handle sampler) = 0;
  virtual void   DrawIndexed(Handle cmd, const DrawIndexedDesc&) = 0;
  virtual void   EndRenderPass(Handle cmd) = 0;
  virtual void   EndFrame(Handle cmd) = 0;                        // 提交 + Present
  virtual void   WaitIdle() = 0;

  virtual void ResizeSwapchain(Extent2D) = 0;
};

// 唯一后端入口。上层只见 IRHI。
std::unique_ptr<IRHI> CreateRHIBackend(BackendKind kind, const SwapchainDesc& desc);

} // namespace stratum::rhi
```

### 8.3 `RenderQueue::Submit / Flush`

```cpp
// include/stratum/render/render_queue.h
#pragma once
#include <vector>
#include "stratum/rhi/irhi.h"
#include "stratum/rhi/sort_key.h"

namespace stratum::render {

struct DrawCmd {
  rhi::Handle pipeline = rhi::kInvalidHandle;
  rhi::Handle vertexBuffer = rhi::kInvalidHandle;
  rhi::Handle texture = rhi::kInvalidHandle;
  rhi::Handle sampler = rhi::kInvalidHandle;
  rhi::DrawIndexedDesc draw{};
};

class RenderQueue {
 public:
  void BeginFrame(const rhi::RenderPassDesc& pass) { m_entries.clear(); m_pass = pass; m_nextIndex = 0; }

  // 深度参与：不透明/透明的 3D 与世界空间 2D。depth24 只能来自 sort::QuantizeDepth。
  void Submit(std::uint8_t layer, std::uint16_t material, std::uint32_t depth24, const DrawCmd& cmd) {
    if (m_nextIndex < 0xFFFFu) ++m_nextIndex;        // 饱和，不回绕
    else ++m_saturated;
    m_entries.push_back({sort::SortKey::Build(layer, material, depth24, m_nextIndex), cmd});
  }
  // 屏幕空间：depth 恒 0（契约，不是优化）
  void SubmitScreen(std::uint8_t layer, std::uint16_t material, const DrawCmd& cmd) {
    Submit(layer, material, 0u, cmd);
  }

  // 统计在队列侧累计（与 backend 无关），是 A4 四项相等的唯一口径
  void Flush(rhi::IRHI& rhi, rhi::Handle cmd, rhi::Stats& stats);

 private:
  struct Entry { sort::SortKey key; DrawCmd cmd; };
  std::vector<Entry> m_entries;                     // 每帧 clear 复用，不重新分配（reserve 到 32k）
  rhi::RenderPassDesc m_pass;
  std::uint16_t m_nextIndex = 0;
  std::uint32_t m_saturated = 0;
};

} // namespace stratum::render
```

```cpp
// src/render/render_queue.cpp
void RenderQueue::Flush(rhi::IRHI& rhi, rhi::Handle cmd, rhi::Stats& stats) {
  std::stable_sort(m_entries.begin(), m_entries.end(),
                   [](const Entry& a, const Entry& b) { return sort::KeyLess(a.key, b.key); });

  stats.passes += 1;
  stats.queueItems += std::uint32_t(m_entries.size());
  stats.indexSaturated += m_saturated;

  rhi.BeginRenderPass(cmd, m_pass);
  rhi::Handle lastPipe = rhi::kInvalidHandle, lastVb = rhi::kInvalidHandle,
               lastTex = rhi::kInvalidHandle, lastSmp = rhi::kInvalidHandle;
  bool first = true;

  for (const Entry& e : m_entries) {
    const DrawCmd& d = e.cmd;
    if (first || d.pipeline != lastPipe) {
      rhi.BindPipeline(cmd, d.pipeline); lastPipe = d.pipeline; ++stats.pipelineSwitches;
    }
    if (first || d.vertexBuffer != lastVb) { rhi.BindVertexBuffer(cmd, d.vertexBuffer); lastVb = d.vertexBuffer; }
    if (first || d.texture != lastTex || d.sampler != lastSmp) {
      rhi.BindTexture(cmd, d.texture, d.sampler); lastTex = d.texture; lastSmp = d.sampler;
    }
    rhi.DrawIndexed(cmd, d.draw);
    ++stats.draws;
    stats.vertices += d.draw.indexCount;
    first = false;
  }
  rhi.EndRenderPass(cmd);
  m_entries.clear();
  m_nextIndex = 0;
  m_saturated = 0;
}
```

> `stats` 在这里是**队列侧口径**（A4 的唯一判据）。`IRHI::GetStats()` 只是后端内部诊断（例如 GL 驱动侧计数），两者不混用。

### 8.4 `NullBackend`

```cpp
// src/rhi/null/null_backend.cpp
namespace stratum::rhi {
namespace {
class NullBackend final : public IRHI {
 public:
  explicit NullBackend(const SwapchainDesc&) { m_caps.maxTextureSize = 16384; m_backBuffer = Make(HandleKind::Texture); }

  BackendKind Kind() const override { return BackendKind::Null; }
  const Caps&  GetCaps() const override { return m_caps; }
  const Stats& GetStats() const override { return m_stats; }
  Handle GetBackBuffer() const override { return m_backBuffer; }

  Handle CreateBuffer(const BufferDesc&) override { return Make(HandleKind::Buffer); }
  void   WriteBuffer(Handle, std::uint64_t, const void*, std::uint64_t) override {}
  Handle CreateTexture(const TextureDesc&) override { return Make(HandleKind::Texture); }
  Handle CreateSampler(const SamplerDesc&) override { return Make(HandleKind::Sampler); }
  Handle CreateShader(const ShaderDesc&) override { return Make(HandleKind::Shader); }
  Handle CreatePipeline(const PipelineDesc&) override { return Make(HandleKind::Pipeline); }
  void   Destroy(Handle) override {}

  Handle BeginFrame() override { return Make(HandleKind::CommandBuffer); }
  void BeginRenderPass(Handle, const RenderPassDesc&) override { ++m_stats.passes; }
  void SetViewport(Handle, const Viewport&) override {}
  void BindPipeline(Handle, Handle) override { ++m_stats.pipelineSwitches; }
  void BindVertexBuffer(Handle, Handle) override {}
  void BindTexture(Handle, Handle, Handle) override {}
  void DrawIndexed(Handle, const DrawIndexedDesc& d) override {
    ++m_stats.draws;
    m_stats.vertices += d.indexCount;
  }
  void EndRenderPass(Handle) override {}
  void EndFrame(Handle) override {          // A3：每帧一行
    ++m_frame;
    std::printf("frame=%u draws=%u passes=%u pipes=%u verts=%llu\n", m_frame, m_stats.draws,
                m_stats.passes, m_stats.pipelineSwitches,
                static_cast<unsigned long long>(m_stats.vertices));
    m_stats = Stats{};
  }
  void WaitIdle() override {}
  void ResizeSwapchain(Extent2D) override {}

 private:
  Handle Make(HandleKind k) { return (std::uint64_t(k) << 56) | (++m_serial & 0x00FFFFFFFFFFFFFFull); }

  Caps m_caps{};
  Stats m_stats{};
  Handle m_backBuffer = kInvalidHandle;
  std::uint32_t m_frame = 0, m_serial = 0;
};
} // namespace

std::unique_ptr<IRHI> CreateNullBackend(const SwapchainDesc& d) { return std::make_unique<NullBackend>(d); }
} // namespace stratum::rhi
```

> 注意：`m_stats` 是**后端内部诊断**（每帧清零、`EndFrame` 打印）；A4 的等价判据用的是 `RenderQueue::Flush(..., stats)` 的队列侧计数。两者的 `draws` 理应相等，但只有后者是契约。

### 8.5 `main` 主循环骨架

```cpp
int main(int argc, char** argv) {
  auto opt = ParseArgs(argc, argv);                     // --backend= --scene= --frames= --post=
  platform::Window window({1280, 720, "stratum"});
  auto rhi = rhi::CreateRHIBackend(ParseBackend(opt.backend), {window.NativeHandle(), {1280, 720}, true});

  render::Renderer renderer(*rhi);                      // 只依赖 IRHI
  scene::World world;
  asset::LoadScene(world, opt.scenePath);               // P0：同步加载

  render::RenderQueue queue;
  rhi::Stats stats;                                     // 队列侧口径（A4 的唯一判据）
  render::StatsPrinter printer;                         // 每 1s 打印 + 清零
  for (std::uint32_t frame = 0; !opt.frameLimit || frame < opt.frameLimit; ++frame) {
    if (!window.Poll()) break;
    const float dt = window.Tick();

    world.Update(dt);                                   // Transform 脏标记 + 相机
    world.Extract(queue, renderer.Pipelines());         // 3D/2D/HUD → Submit / SubmitScreen

    const rhi::Handle cmd = rhi->BeginFrame();
    queue.Flush(*rhi, cmd, stats);                      // 排序 + 剪枝 + Draw + 计数（backend 无关）
    rhi->EndFrame(cmd);
    printer.Tick(stats, dt);                            // 打印四个数字 + sort us
  }
  rhi->WaitIdle();
  return 0;
}
```

---

## 9. 三个最容易踩的坑

| # | 坑 | 症状 | 规避（已固化到流程） |
| --- | --- | --- | --- |
| 1 | **抽象层泄漏**：为了跑通三角形，在 `irhi.h` 里塞 `GLuint`，或在 `GLBackend` 里做"顺手"的合批/丢 draw | P2 换 Vulkan 时上层大面积重写；Null 与 GL 的 draw 数不等 | I1/I3 + `check_rhi_purity.ps1`（A1）+ **A4 四项数字相等**（数字不等就无法蒙混） |
| 2 | **深度语义分裂**：3D 用 clip z、2D 用 `transform.z`、UI 写 0，三条路径混进一个 24bit 字段 | 精灵时隐时现、贴花穿透地面、UI 偶尔被 3D 挡住，且不稳定复现 | 单一 `QuantizeDepth` + §4.1 三来源表 + `screenDepthViolation` 计数 + §4.7 的 13 组单测 |
| 3 | **为省 draw call 把 material 提到 depth 之前**（尤其透明段） | 不同材质的半透明片混合顺序错误，画面像"随机闪烁的玻璃" | `KeyLess` 是唯一比较器：透明段 depth 必须在前；合批只能在"排序后连续 run"内合并（§4.8）；A7 按 run 数验收 |

补充两个次高频坑（不进前三，但已在规范里堵住）：

- **NaN/Inf depth**：`std::clamp` 不处理 NaN，`(uint32)NaN` 是 UB。已在 `QuantizeDepth` 里短路 + 计数。
- **把排序键 depth 当 `gl_FragDepth` 用**：排序用的线性视距量化与硬件非线性 z 不是一回事，混用会导致 z-fighting 且极难定位。

---

## 10. 风险与待决项（ADR 摘要）

| ADR | 决策 | 代价 | 若被推翻的后果 |
| --- | --- | --- | --- |
| ADR-001 | 1 个抽象基类（`IRHI`，录制方法以 `Handle cmd` 为第一参数）+ 句柄，而不是 7 个接口类 | 句柄 kind 校验需要自己写；P2 多线程录制时要把录制方法搬进 `ICommandBuffer` | 接口对象化后，上层调用形态全改，P0 代码作废 |
| ADR-002 | GL 4.6 作为第一个后端（P0），Vulkan 为 P2 | P0 无法验证 Vulkan 的显式同步/内存类型 | 若 Vulkan 提前到 P1，编辑器与 Vulkan 同时开工，单人在 6 周内不可能 |
| ADR-003 | P0 每帧 1 个 RenderPass（类切换靠 pipeline）；P1 才拆成 Main(HDR) + Post + UI 三个 | P1 引入 attachment 切换与 barrier；阴影/多目标仍要再改 | 提前拆 pass 会让 P0 多出 barrier/分屏代码，直接吃掉 2 天 |
| ADR-004 | 位布局冻结，但排序方向由 `layer` bit6 在比较器内决定；`material` 高位不主导排序 | 失去"单条 uint64 比较"；`material` 只作平局位 | 若强制单条 int 比较，则必须反转 depth（违反约束）且透明混合错误（§4.4 实测反例） |
| ADR-005 | 同一 pass 内正确深度排序要求同一 layer 值（layer 优先于 depth） | 分层能力换可预测性；跨层不能深度交错 | 若改成 depth 全局优先，就无法做"雨幕总在水面之上"这类强制分层 |
| ADR-006 | `index` 由 `RenderQueue` 分配 | 提交方无法控制平局顺序 | 若由提交方给，两个模块可能用同一 index，平局顺序不确定 |

待决（需要产品决策，不阻塞 P0）：

1. 目标帧率与分辨率基线（当前按 1080p / 60fps 软目标）。
2. 是否在 v1.0 承诺 macOS（MoltenVK 而非 GL 4.6 —— macOS 只支持 GL 4.1，**这一条会影响 P0 的"GL 4.6"前提**，若必须支持 macOS 则 P0 的 GL 版本要降到 4.1 或直接以 Vulkan/MoltenVK 为主）。
3. 字体是否走 SDF（P1 之后）。

---

## 附录 A：验收数字的测量口径

| 数字 | 谁打印 | 怎么测 | 备注 |
| --- | --- | --- | --- |
| `draws` | `RenderQueue::Flush`（非 backend） | 一次排序遍历中数 `DrawIndexed` 次数 | 保证 Null/GL/VK 三后端同值；`IRHI::GetStats()` 只作后端诊断 |
| `passes` | `RenderQueue::Flush` | 数 `BeginRenderPass` 调用 | P0 恒为 1 |
| `pipelineSwitches` | `RenderQueue::Flush` | 相邻两条命令 pipeline 不同则 +1（首条算 1） | 同上 |
| `vertices` | `RenderQueue::Flush` | 累加 `indexCount` | 同上 |
| `sort us` | `RenderQueue::Flush` | `steady_clock` 包住 `stable_sort` | 只观察，不进 gate |
| 像素差 | `tools/img_diff`（P0 用 Python/numpy 脚本） | 容差 ±2/255 的差异像素占比 | 参考帧入仓 |
| SSIM | 同脚本 | 全局 SSIM | 仅 P2 用 |
| `indexSaturated / nanDepth / screenDepthViolation / unknownLayer` | `RenderQueue` | 计数器 | 非 0 即测试失败（溢出压力测试除外） |

## 附录 B：`目标.txt` 覆盖矩阵

| 原文段 | 主题 | 本文件位置 | 落点 |
| --- | --- | --- | --- |
| L1-19 | 总体架构、ECS、资源、物理、模块划分图 | §2、§6.1/6.2、§1.5 | 结构=§2；ECS=P1；物理=不做 |
| L21-29 | 渲染管线：队列/合批/相机/深度/后处理/RenderPass/伪代码 | §4、§5、§8.3 | P0（除后处理/分屏=P1/P2） |
| L31-39 | ECS 与场景系统、序列化 | §6.2（B2） | P1 |
| L41-49 | 编辑器 | §6.2（B6） | P1，P0 明文禁 |
| L51-61 | MVP 计划、目录结构、里程碑、代码骨架、Vulkan 预留 | §6.1、§7、§8、§1.1 | P0；"预留"改为"按 Vulkan 约束反向约束接口" |
| L63-71 | 可编译类（RenderQueue/SortKey/SpriteBatch/Camera/TransformHierarchy） | §8.3、§4 | P0（`SpriteBatch`/`TransformHierarchy` 在 W3/W2 落地） |
| L73-81 | 性能优化与调试 | §6.3、§1.5 | P2（多线程/分配器明确不做） |
