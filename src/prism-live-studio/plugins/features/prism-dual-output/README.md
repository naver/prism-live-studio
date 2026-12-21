# prism-dual-output 对外接口

供**推流侧**消费竖屏画布的跨插件接口（录制/回放缓冲/虚拟摄像机只处理横屏主视频，不消费本接口）。**零链接**：全部经 libobs 全局 `proc_handler` / `signal_handler` 交互，消费方不 include 本插件任何头文件、不链接本插件。


- 线程约定：**所有信号在 UI 线程发出**；画布、视频等状态 procs **必须在 UI 线程调用**（内部读取无锁状态，与集合切换等 UI 线程释放动作竞争；返回的指针随后可交给输出线程使用）。`prism_dual_output_should_block_output_start` 只读取原子标志，可从输出回调线程调用。

### ⚠️ 接入必读（两条硬约束，违反会静默失效或崩溃）

**1. 连接信号与首次查询必须在 `OBS_FRONTEND_EVENT_FINISHED_LOADING`，不要放在 `obs_module_load`。**

libobs 的 `signal_handler_connect` **不会**创建尚未声明的信号：找不到就只打一句 `signal '...' not found` 警告后返回，且该函数**无返回值可判断成败**（`libobs/callback/signal.c`）。本插件的信号在**本插件的** `obs_module_load` 里声明，而 OBS 的模块加载顺序不作保证——消费方若先加载并在自己的 `obs_module_load` 里 connect，三个信号会**全部静默连接失败**，此后永远收不到任何通知（会一直攥着已失效的 `video_t*`）。在 `FINISHED_LOADING` 时所有模块都已加载完毕，连接必然成功。

同理，dual output 因持久化在启动时恢复为开启时**不会**补发 `on`——在 `FINISHED_LOADING` 里主动调一次 `prism_dual_output_get_enabled` 查询当前状态。

**2. 只要还持有 `video_t*`，就必须同时持有 canvas 的强引用，并在**自己的输出确认完全停止之后**才一起释放。**

`obs_canvas_get_ref`（或直接调 `prism_dual_output_get_canvas`，它已 +1）拿到引用。原因：切换场景集合时前端会销毁本插件的画布，而 `obs_canvas_destroy` → `obs_canvas_clear_mix()` **直接释放 video mix，全程不检查是否还有活动输出**（`libobs/obs-canvas.c`）。而 `off` 虽然是在拆除前**同步**发出的，但 `obs_output_stop()` 本身是异步的——只在 `off` 回调里调一次 stop 并不能保证编码器线程已经停下。持有 canvas 引用可让画布与其 mix 存活到你真正停稳为止（代价仅是竖屏流在这几秒内继续输出旧集合的画面），否则就是编码器线程读已释放内存。

> 其余会重建 mix 的路径**无需**担心：`obs_reset_video` 与 `obs_canvas_reset_video` 都以 `obs_video_active()` 为门（它扫描全部 mix 的 `raw_active` 与 `gpu_encoder_active`），只要竖屏输出在跑就会被拒绝。**唯一没有保护的就是场景集合切换（及退出前的清理）。**

- 过渡窗口：`off` 发出到下一次 `on` 之间，四个查询 proc 统一报告未就绪（`enabled=false`、canvas/video=null、info invalid）——不存在"enabled 为 true 但拿到不可用 canvas"的组合。

## Procs（全局 `obs_get_proc_handler()`）

| Proc | 出参 | 说明 |
|---|---|---|
| `prism_dual_output_get_enabled` | `bool enabled` + `int generation` | 竖屏接口**是否就绪**（= 已宣告且未关闭/替换）。开关虽开但激活未完成（如推流中切集合、延迟激活）时为 false——四个查询 proc 使用同一就绪门，`enabled=true` 时 canvas/video 一定可消费。`generation` 为当前代次（每个新就绪 canvas 自增），仅用于两侧日志对齐；错过启动 `on` 而靠本 proc 自举时也能拿到 |
| `prism_dual_output_get_user_enabled` | `bool enabled` | **用户开关的原始状态**（侧边栏 ON/OFF）。可以为 true 而 `get_enabled` 为 false（过渡期：切集合、激活被拒的重试窗口）——需要区分"用户关了"和"开着但资源暂不可用"时用这个 |
| `prism_dual_output_should_block_output_start` | `bool blocked` | 场景集合模态操作等待期间为 true；用于在输出回调中拒绝启动，线程安全，可从输出线程调用。 |
| `prism_dual_output_get_canvas` | `ptr canvas` | 竖屏 `obs_canvas_t*`。**+1 引用，调用方必须 `obs_canvas_release`**；未就绪时为 null。持有它是使用 `get_video` 的**前置义务**（见上方硬约束 2） |
| `prism_dual_output_get_video` | `ptr video` | 竖屏混合的 `video_t*`（**借用指针**，画布 mix 持有）。开启期间有效；收到 `video_updated`、`off` 或场景集合切换通知后必须重取/放弃 |
| `prism_dual_output_get_video_info` | `bool valid` + `int base_width/base_height/output_width/output_height/fps_num/fps_den` | 竖屏 ovi（= 横屏宽高对调）。`valid=false` 表示未开启。注意 calldata 的整型槽位实际是 **`int64_t`**——请用 `calldata_int()` 接收后再自行收窄，不要按 32 位 `int` 直接取 |

## Signals（全局 `obs_get_signal_handler()`）

六个信号**均带 `int generation`**（每个新就绪 canvas 自增，与日志里的 `generation=` 同源）：用 `calldata_int(cd, "generation")` 取，仅用于把消费侧日志与本插件日志串成一条时间线。**不是多代并存模型**——同一时刻只有一代可消费（激活被拒时场景集合的 `changed` 会延迟，不会两代同时存在）；不读该字段的消费方行为完全不变。

| Signal | 参数 | 时机与义务 |
|---|---|---|
| `prism_dual_output_on` | `ptr canvas`（借用，回调期间有效；欲持有请自行 `obs_canvas_get_ref`）+ `int generation` | 竖屏画布视频**就绪之后**。可以开始建输出 |
| `prism_dual_output_off` | `int generation` | **永久关闭前**（关闭开关 / 退出），此刻画布仍有效。消费方应在回调内**发起停止竖屏输出**并放弃 `video_t*`；canvas 引用则**推迟到输出真正停稳后**再释放（硬约束 2——`obs_output_stop` 是异步的，提前释放会让集合切换把 mix 释放在编码器脚下）。 |
| `prism_dual_output_scene_collection_changing` | `int generation` | **切换场景集合、销毁旧画布之前**。停流与释放义务和 `off` 完全一致，但用户开关保持 ON，且本路径不会发送通用 `off/on`。 |
| `prism_dual_output_scene_collection_changed` | `ptr canvas`（借用，回调期间有效；欲持有请自行 `obs_canvas_get_ref`）+ `int generation` | 新场景集合的 canvas/video **就绪之后**。消费方重新获取并建立竖屏输出；这是 `scene_collection_changing` 的配对事件。 |
| `prism_dual_output_video_updated` | `ptr canvas` + `int generation` | 画布视频被**重建**。注意：**主视频的任何一次 reset 都会重建竖屏 mix**（即使分辨率等参数全部未变，libobs 的 restore_canvases 也会销毁重建）。⚠️ 时序：旧 `video_t*` 在 reset 发生的**那一刻**就已失效（libobs 无 pre-reset 钩子，本信号不可能先于失效到达）——收到本信号是"重取"的指令而非"即将失效"的预告；一次 reset 可能触发**两次**本信号（同步早通知 + 参数重建后再通知），重取是幂等的。若 reset 后竖屏参数重建被拒（推流中改主设置等），将改发 `off`（接口转未就绪，重试成功后再 `on`） |

| `prism_dual_output_off_refused` | `int generation` | 用户点了关闭但**被护栏拒绝**（竖屏 mix 仍有活动输出）。纯**告知性**信号：状态未变、画布仍有效、不要求消费方做任何事。推流侧可据此提示用户"请先结束竖屏直播"或发起优雅停止；不处理也不影响功能（本插件只记日志） |

## 关闭护栏

竖屏 mix 仍有活动输出时，用户关闭 dual output 会被**拒绝**（开关自动弹回，日志 `dual output off refused`，同时发 `prism_dual_output_off_refused`）。检测为双检：raw 帧消费者（`video_output_active`）**加**绑定竖屏 mix 的活动编码器枚举（覆盖 GPU 纹理编码——NVENC 等不置位 raw_active）。编码器按 **`obs_encoder_parent_video()`** 匹配：设了 FPS divisor 的编码器（Multitrack 路径）从 `obs_encoder_video()` 返回的是 `fps_override` 代理，按它比较会漏判。消费方停止输出后用户方可关闭。

## 消费示例

```cpp
// ---- 在 OBS_FRONTEND_EVENT_FINISHED_LOADING 里做，不要在 obs_module_load ----
// (硬约束 1：模块加载顺序不保证，提前 connect 会静默失败)
signal_handler_t *sh = obs_get_signal_handler();
signal_handler_connect(sh, "prism_dual_output_on", on_dual_output_on, this);
signal_handler_connect(sh, "prism_dual_output_off", on_dual_output_off, this);
signal_handler_connect(sh, "prism_dual_output_scene_collection_changing", on_dual_output_off, this);
signal_handler_connect(sh, "prism_dual_output_scene_collection_changed", on_dual_output_on, this);
signal_handler_connect(sh, "prism_dual_output_video_updated", on_video_updated, this);
signal_handler_connect(sh, "prism_dual_output_off_refused", on_off_refused, this); // 可选

// 查询当前状态（启动时持久化恢复为开启时不会补发 on）
calldata_t cd;
calldata_init(&cd);
proc_handler_call(obs_get_proc_handler(), "prism_dual_output_get_enabled", &cd);
bool ready = calldata_bool(&cd, "enabled");
calldata_free(&cd);

// ---- 建输出：canvas 引用与 video_t 必须同时取、同时（停稳后）放 ----
// (硬约束 2：集合切换会销毁画布并释放 mix，不检查活动输出)
calldata_init(&cd);
proc_handler_call(obs_get_proc_handler(), "prism_dual_output_get_canvas", &cd);
m_canvas = static_cast<obs_canvas_t *>(calldata_ptr(&cd, "canvas")); // 已 +1，先存起来
calldata_free(&cd);

calldata_init(&cd);
proc_handler_call(obs_get_proc_handler(), "prism_dual_output_get_video", &cd);
auto video = static_cast<video_t *>(calldata_ptr(&cd, "video"));
calldata_free(&cd);

if (m_canvas && video)
    obs_output_set_media(output, video, obs_get_audio()); // 音频走主管线（设计决策：竖屏无独立音频）

// ---- off / scene_collection_changing 回调：发起停止，但引用留到停稳再放 ----
static void on_dual_output_off(void *data, calldata_t *)
{
    auto self = static_cast<Consumer *>(data);
    obs_output_stop(self->output);   // 异步：此刻编码器可能还在跑
    self->video = nullptr;           // 立刻不再使用 video_t
    // m_canvas 不在这里释放！在输出的 stop 信号/OBS_OUTPUT_STOPPED 回调里：
    //   obs_canvas_release(self->m_canvas); self->m_canvas = nullptr;
}
```

## Vertical Stats 竖屏统计 Dock

- 生命周期：与预览 Dock 同构的常驻模型——`activate()` 经 `obs_frontend_add_dock_by_id("prismDualOutputStats")` 注册并弹出，`deactivate()` 仅隐藏（`setVisible(false)`）而不 `obs_frontend_remove_dock` 移除。这样停靠位置在会话内关闭/重开保持不变，重启后由窗口状态记忆恢复；View > Docks 菜单项常驻（与预览 Dock 一致）。X 仅隐藏；几何与可见性持久化在用户配置（与预览 Dock 同一套 `DualOutput` 段，`StatsDock*` 键）。
- 顶部两项：FPS 与 Skipped frames(encoding lag) 均取竖屏 mix 真实计数（`video_output_get_total_frames/skipped_frames`；FPS 由 total 帧数的 tick 间增量采样）。Average render time 与 Missed frames(rendering lag) 是横竖屏共享渲染管线指标，不在竖屏 Dock 中显示。
- The Vertical Stream row reports counters from the active OBS service output whose encoder uses the vertical canvas.
- 结束态刻意偏离 OBS 原生：直播结束保留终值显示灰色 Inactive，下次开播清零重统（OBS 原生是停播即清零）；其余（2s 刷新、状态色、±1%/±5% 阈值、Reset 语义）与 OBS Statistics 一致。

## 其他事实

- 竖屏分辨率 = 主视频分辨率宽高对调（base 与 output 均是），其余视频参数与主视频一致；主分辨率变更会触发 `video_updated`。
- 音频：竖屏不建独立音频管线，直接使用 `obs_get_audio()`（每个竖屏源同时存在于横屏场景，音频天然活跃）。**边界**：本接口只保证"竖屏与横屏共用同一音频管线"；音轨选择（老 PRISM 的 `TrackIndexV`）、音频码率、编码器参数均由推流侧自行配置，不经本接口。
- 竖屏编码器的缩放：老 PRISM 对竖屏禁用 rescale，直接用 `get_video_info` 的尺寸；本接口不代做任何缩放决策。
- 接口注册在全局 handler 上且 libobs 无反注册 API；模块仅在应用退出时卸载，属 libobs 惯例生命周期。
