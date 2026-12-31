# PGST Mod — 《酒鬼女神的酒诡》1.0.2.3104（x64）

当前版本：**v0.31.8**（原生 MP3 音频 + 起始秒/seek + A8 新杯识别过滤旧轮残留 + 3D 透视图片变换 + ESP 真 world→screen + CE 式内存值扫描 + …）

> PGST = *Pukey Goddess Shot Trick*（《酒鬼女神的酒诡》，独立单机游戏）。技术类别：Internal Trainer / injected DLL Mod；这里的 Mod 本身不是独立客户端。

## v0.31.7：原生独立音频（`ui.load_audio`）

- 新增 `ui.load_audio(path)` + `ui.audio_play/stop/set_loop/is_playing/pause/resume/is_paused/duration`。音频条目复用视频的 `LuaVideo` PCM/waveOut 实现，但不需要视频流，也不建 D3D 纹理；MP3 等音频文件可直接加载。
- 纯音频条目 `audioOnly=true`：`ui.audio_play` 直接写入整段 PCM；`LuaVideoTick` 用 `WHDR_DONE` 判断播完并在 `loop=true` 时重新开始。暂停/恢复、最小化停播、脚本停止释放沿用现有机制。
- `ui.load_video` 路径没有改动；audio/video id 共用媒体表，`audio_*` 与 `video_*` 为同一组底层函数的别名。

## v0.31.8：音频起始秒 / seek

- `ui.audio_play(id[, startSeconds])`：可选起始秒数，按 PCM byte offset（block 对齐）开始写 waveOut；超过时长按 0 秒。循环播完回到整首开头。
- `ui.audio_seek(id, seconds)`：对播放中/已暂停的 audio id 跳转并从该位置继续（保持暂停状态）；不在播放/暂停中返回 false；video id 返回 false。

## v0.30.0–v0.30.2：UI 控件包 + 图片增强 + 音视频（含 tab/alpha/pitch/生命周期修复）

- UI 新增（`ui.*`）：`input_text_multiline`、`tab_bar`/`tab_item`、`table`（自动列名或手动 `table_setup_column`）+ `table_headers_row/next_row/next_column/set_column/column_count`、`menu_bar`/`main_menu_bar`/`menu`/`menu_item`、`open_popup`/`is_popup_open`/`popup`/`close_current_popup`、`open_modal`/`modal`/`close_modal`、`listbox`、`plot_lines`/`plot_histogram`。`ui.window` opts 加 `menu_bar=true`。`style_var` 补齐 ImGui 的 vector 样式（ItemSpacing/FramePadding/WindowPadding/CellPadding/WindowTitleAlign/ButtonTextAlign/…）和大量标量。`load_font(path,size,cjk,extraChars)` 支持自定义 Glyph 字符集（builder 把 extraChars 加进 cjk/默认范围）。
- **Tab 点不动的根因（v0.30.1 修复）**：v0.30.0 给 tab_bar/tab_item 套了自增 `LuaUINextId()+PushID`。选中 Tab 的回调会绘制不同数量的按钮/输入框，消耗不同数量的自增 ID → 后续 Tab 的 ID 每帧漂移 → 点击无法切换。修复：直接使用用户传入的 id/label 作为稳定 ImGui ID（不再 PushID）。同 tab_bar 内 label 必须唯一。实测点开「表格」后日志出现 `UI_TEST table_column_count=3`，视频/表格等 Tab 可切。
- 图片：`ui.load_gif(path)`（GDI+ 解全部帧 + 每帧 delay，按经过时间循环当前帧）、`ui.gif_frame_count(id)`、`ui.create_texture(w,h,rgba)`（内存 RGBA 纹理）、`ui.draw_image_uv(...9个参数+可选tint/rounding)`（UV 裁剪）、`ui.draw_image_sliced(...,left,right,top,bottom)`（九宫格，border=源像素）。`ui.image/image_button/draw_image` 自动使用 GIF 当前帧 SRV。v0.30.0 实测 `ui_test.gif 64x64 frames=4 id=2` 加载成功；`ui.load_image` 480x200 banner 成功。
- 音视频：新增 Media Foundation `IMFSourceReader` 视频解码 + waveOut 音频播放。API：`ui.load_video(path[,maxDim=960])`、`ui.video_image(id[,w,h])`、`ui.video(id,x,y,w,h[,rgba])`、`ui.video_play/stop/set_loop/is_playing/duration/size`。音频整段解码为 PCM 缓存（实测 48kHz 双声道 16bit），waveOutPrepareHeader+waveOutWrite 一次播完；循环时 seek 0、解码首帧并重启音频。每帧 `LuaPollVideos()`（LuaPollEvents 内）按 frameMs 推进。
- **只闻其声不见其图（v0.30.1 修复）**：MFVideoFormat_RGB32 (X8R8G8B8) 的 alpha 字节通常为 0；用作 B8G8R8A8 纹理 + ImGui 带 alpha 采样 → 全透明。修复：拷贝时 `uint32 px |= 0xFF000000`。实测修复后用户截图可见低清 sample 视频画面（有图有声）。
- **画面斜着（v0.30.1 修复）**：`测试.mp4` 1918×1078，MF 的 `MF_MT_DEFAULT_STRIDE=7672`，但解码缓冲实际 len=8,355,840=1920×1088×4（真实 pitch 7680），逐行按 7672 读 → 每行错位 8 字节 → 斜。修复：优先 `IMF2DBuffer::Lock2D`；拿不到（实测 locked2d=0）则从 len 反推：从 width*4 到 +4096 以 4 步进找满足 `len%cand==0 && rows∈[height,height+64]` 的最小 pitch。数学验证 1918×1078→7680；低清 640×360 `first frame pitch=2560 len=942080`（补到 368 行，前 360 行有效）。
- **卸载/停止 lua 后音频不停（v0.30.1 修复）**：`LuaVideo` 加 `owner=lua_State*`。`LuaStopScript` / `LuaShutdownRuntime` 调 `LuaReleaseMediaForState(state)`：waveOutReset + Unprepare + waveOutClose + 释放 reader/texture，标 closed；`LuaVideoGet` 拒绝 closed id，重新加载同路径时缓存检查跳过 closed 条目。日志新增 `MEDIA: release video id=... (lua state stopped)`。v0.30.2 又加：游戏窗口最小化（IsIconic）时 `LuaPollVideos` 停掉所有视频与音频（`MEDIA: stop video id=... (game window minimized)`）。
- 卡顿：用户反馈 1080p `测试.mp4` 播着很卡。尝试在 `load_video` 默认 maxDim=960 时给 wanted type 设 960×540，但 `SetCurrentMediaType` 被 SourceReader 拒绝（0xC00D36B4），代码自动回退 native；随后用户找到 `sample-10s-360p.mp4`（640×360 29.97fps H264 10.22s，25MB→2.1MB），默认测试脚本改用这个低清样本 + 自动播放，同时保留「加载1080p测试.mp4」按钮。低清实际 `MEDIA: video reader 640x360 stride=2560 frameMs=33.367 duration=10.22s`、`first frame pitch=2560 locked2d=0 len=942080`、`autoplay ok=true play=true`。性能仍待观察（如还卡可加丢帧/限20fps/自建 IMFVideoProcessor 缩放）。
- 实测记录：PID312（build_v300 首测）日志有 `UI_TEST ... popup closed n=1/2`、`modal closed n=1`、`button clicked n=1..7`、`listbox changed -> 0/1/2`；切 Tab 后 `table_column_count=3`。PID8504（build_v304）低清自动播放日志见上。无 Lua error、无 SEH。`.webm` 未测。

## v0.31.3：A8 过滤旧轮残留，新一局 6/7 只杯时直接识别新 3 只

- 现象：新一局酒杯已生成但上一轮 3 个 `BCS_Glass` 还没被清，raw 扫描 6/7 只 → 原 `all.size()==3` 的 ready 永远不成立，要等游戏清旧杯。
- 发现：`drinkData+0xA8` 是递增序号。实测（PID21512/build_v314）`Glass A8 filter: raw=7 selected: ... A8=18/17/16 at lat -26/0/26`；历史 6 只时旧轮 A8=9/10/11、新轮 12/13/14，清掉旧杯后剩下的正好是 A8 最大的三个。
- 实现：`SelectNewestGlassSet(raw)` 按 `fieldA8` 降序取 3（tie-break glass 指针）再按 lateral 排序；只有这三个进入 `g_glasses` / `game.glasses()` / UI / ESP / set_cup。raw 6/7 个仍用于 consumed 诊断。`raw.size()<=3` 原样使用。
- result: 用户在 v0.31.3 实测“准了 牛逼”。A8 过滤日志 + `Glasses raw scan: 3 glasses` 同时出现；ready 立即通过。

## v0.31.2：3D 透视图片变换（draw_image_quad / draw_image_3d / project_world）

- `ui.draw_image_quad(id, x1,y1..x4,y4, r,g,b,a, u0,v0,u1,v1, subdiv)`：四角 square→quad homography + `subdiv×subdiv` 小格 AddImageQuad，修正 ImGui 两个仿射三角形的扭曲。默认 subdiv=8，max32。
- `ui.draw_image_3d(id, cx,cy,cz, w,h, yaw,pitch,roll, ...)`：世界坐标中心/宽高 + roll(X)→pitch(Y)→yaw(Z) 旋转，四角用 `ProjectWorldLocationToScreen` 投影，再 homography 细分绘制；成功返回 true，无 PC/不可见返回 false。`ui.project_world(x,y,z)` 返回 `sx,sy,true` 或 nil。
- 实测 build_v313 PID17704，quad3d_test.lua：屏幕梯形 (480,150)(920,120)(1010,410)(420,440) 12x12；世界图 (0,-70,140) 60x25 yaw25 pitch12 roll-8，`draw3d_ok=true project_center=680.0,538.96`。截图 `notes/v0.31.2_quad3d.png`：锥形屏幕图、旋转世界图都显示正常，无 Lua error/SEH。
- 只是图像平面的透视变换，不是任意 3D 网格/深度测试；仍需在 ui.window 回调里调用 draw（on_draw 机制未改）。

## v0.31.1：ESP 真 world→screen 投影

- ESP 绿框不再用按 lateral 的静态屏幕比例。`DrawCupEspBoxes` 查找 `BP_PlayerController_MainGame_C` 实例与 `ProjectWorldLocationToScreen`，读 UFunction 参数布局，通过 `ProcessEvent` 对每只杯子的世界坐标投影：世界坐标取玻璃杯 `RootComponent +0x110/+0x118/+0x120`（double FVector）。实测三杯 world `(-26,-140,141)/(0,-140,141)/(26,-140,141)` → screen `(443.82,388.88)/(638.00,388.88)/(832.18,388.88)`。
- 布局实测：`WorldLocation@0/24, ScreenLocation@24/16, bPlayerViewportRelative@40, ReturnValue@41, total=42`。每杯 5 次投影（中心、Z-top、Z-bottom、X-left、X-right），透视/分辨率自适应；失败回退旧静态公式。
- 框的世界偏移沿用旧校准换算：`top = RootZ-5.68, bottom = RootZ-18.79, halfWidth=5.06`。日志：`ESP: projection active cup=0 center=(443.8,388.9) box=(406.0..481.6 x 431.3..529.3)`。
- 截图为窗口自动变成 1362x804 后拍摄：三只杯子的绿框都贴合杯身、标签仍是 `左 1度 / 中 5度 / 右 5度`，无 Lua error/SEH。文件 `notes/v0.31.1_esp_projected.png`。

## v0.31.0：CE 式内存值扫描（首扫 + 二扫/多扫）

- 新增 `mem.first_scan(type, value, opts?)`（别名 `scan_value`）：按类型 `i8/i16/i32/i64/u8/u16/u32/u64/f32/f64` 扫描进程的已提交可写页（默认 `writable_only=true, align=类型大小, limit=500000`；`{all=true}` 扫所有可读页）。opts 支持 `min,max,align,limit,writable_only,all`。结果存快照。
- `mem.next_scan(op[,value[,value2]])`（别名 `scan_next`）：`exact/changed/unchanged/increased/decreased/bigger/smaller/range`，逐候选读当前值筛选并更新快照 → 可反复多扫。
- `mem.scan_results([offset[,limit]])` 返回 `{{address=,value=},...}`；另有 `mem.scan_count()` / `scan_reset()` / `scan_truncated()`。
- 实测 build_v311，PID17704，`mem_scan_test.lua` 自测：写唯一 marker 111222333 到自分配地址 → first_scan 17 个且 own addr found=true → 改 +1 changed 10 → exact 3 → 改 +100 increased 3 → 改 +50 decreased 3 → range [40..60] 3 → f32 123.5 指定范围 1 且值正确。first_scan `regions=3109 time_ms=3157 writable_only=1 truncated=0`（全可写页首扫约 3.16s；小范围 0ms）。无 Lua error/SEH。
- v0.31.0 期间修过：`increased/decreased` 曾错误要求 value 参数（已改为无需值）；首扫原为所有可读页（3939 regions，5.5s）→ 默认改为可写页（CE 默认风格），`all=true` 可恢复全可读。首扫是同步执行，会短暂占住渲染线程约 3s。

## v0.30.4：视频暂停/恢复/时间 + 相对鼠标

- `ui.video_pause(id)`：暂停视频 tick（`v->playing=false` 保存暂停点）+ `waveOutPause`；`ui.video_resume(id)`：把 `now-pausedAtMs` 补进 `nextDueMs` 再 `playing=true` + `waveOutRestart`；`ui.video_is_paused(id)`；`ui.video_time(id)` 返回最近解码帧的时间戳（秒，暂停时冻结）；解码帧时记录 `lastTimestampSec=ts/1e7`。`video_stop/play/release` 会清 paused。
- 实测 build_v307，PID17704：`VCTRL pause=true is_paused=true time=1.268 playing=false` → 1.2s `time=1.268 delta=0.000 is_paused=true` → `resume=true ... playing=true` → 1.2s `time=1.869 delta_from_pause=0.601 playing=true`（当时游戏窗口不在前台，render 帧率降低，所以视频 tick 推进比墙钟慢；暂停冻结有效）。log 来自 `webm_test.lua`，同时测了 webm（640x360 15fps 10.22s）仍正常。
- `input.mouse_move_relative(dx,dy)`（别名 `mouse_move_rel`）：`SendInput` `MOUSEEVENTF_MOVE` 发相对位移；仅游戏窗口前台时发送，返回 bool。`webm_test.lua` 窗口里加了「相对鼠标 +20,+10」按钮（人工点击验证；程序未自动点）。
- v0.30.4 源码在 `dll/src/overlay_main.cpp`，构建 `dll/build_v307`。

## v0.30.3：视频性能修复（NV12 直出 + 自写 NV12→BGRA + 2x CPU 降采样）

- **实测瓶颈（独立 mfbench，120 帧平均）**：1080p `测试.mp4` 请求 `MFVideoFormat_RGB32` 经 SourceReader 软件色彩转换：`ReadSample` 平均 **31.70ms/帧**（最大94ms，理论上限31.5fps）——几乎占满 30fps 的 33ms 帧预算，所以“音频对得上但视频一帧一帧、游戏卡”。相同文件请求 `MFVideoFormat_NV12`：`ReadSample` 平均 **2.08ms** + ConvertToContiguousBuffer/Lock ~1.7ms → 解码能力 >400fps。结论：H264 解码不慢，慢的是 RGB32 软件色彩转换 MFT。
- 修复：`ui.load_video(path[,maxDim=960])` 改请求 **NV12**；`LuaVideoDecodeFrame` 自己按 BT.601 limited-range 整数系数（R=298C+409E; G=298C-100D-208E; B=298C+516D）转 BGRA，并写 A=0xFF。`maxDim>0` 时在转换时按 2 的幂次降采样（1080p 1918×1078 → texture **959×539**，约1/4像素）；`maxDim=0` 源尺寸。删除 SourceReader RGB32 缩放尝试。
- NV12 padding：1080p `video reader 1918x1078 NV12 reportedStride=1918 frameMs=33.333 duration=141.10s` → `first frame NV12 pitch=1920 rows=1088 len=3133440`；低清 `video reader 640x360 NV12 reportedStride=640` → `first frame NV12 pitch=640 rows=368 len=353280`。`pitch/rows` 由 len 推得，UV plane offset = pitch*rows。实测 `MEDIA: CPU colour-convert downscale x2 -> texture 959x539 (source 1918x1078)`。
- **验收（PID 17704，build_v306）**：360p sample 自动播放、只读截图为正常公园画面（`notes/v0.30.3_lowres_playback.png`）；用户点 1080p后确认 **“这么牛 播放很牛逼”**。日志确认 1080p 加载成功且无 Lua error/SEH。重载脚本时出现 `MEDIA: release video id=1/2 (lua state stopped)`，重载后重新加载 id=3/4。
- 其他 v0.30.2 特性仍保留：owner=lua_State* 的停止清理、窗口最小化停视频、自定义 Glyph、GIF/内存纹理/UV/九宫格、所有 UI 控件。

## v0.29.0：对局状态 `game.state()` + 变化事件（`BCS_MainGameSubsystem`）

- 发现途径（只读 UE 反射，不改游戏内存、不调游戏 UFunction）：一轮轮 `ue.find` / `ue.props` / `ue.functions` 探测 GObjects，先找到 `BCS_GamePhaseSubsystem`/`BP_GameMode_MainGame_C`，最终在自定义 Subsystem 里定位 `BCS_MainGameSubsystem`（obj `7FF00541B000`）。实测字段：`CurrentPhase` Int@+0xC0、`CurrentTurn` Int@+0x37C、`bIsGamePhase` Bool@+0x58、`bIsFinished1stCheer` Bool@+0x378、`bIsEventScene` Bool@+0x458、`FamRuleGauge` Int@+0x630。
- C++：`RoundStateView g_mainGameAddr` 等加入现有 GObjects 扫描（`ScanGlassesNow` 内，`IsMainGameClassCached` 沿 Super 链识别 `BCS_MainGameSubsystem`），发现时打 `MainGameSubsystem found obj=... phase=... turn=...`。`ReadRoundState()` 读上述字段（带范围校验），`LuaGameState()` 暴露 `game.state()`（别名 `game.round_state()`）→ `{phase,turn,in_game,first_cheer_done,event_scene,fam_rule_gauge,subsystem}`（未发现时 nil）。
- `LuaPollRoundState()` 每帧在 `LuaPollEvents` 里对比上次状态；变化时打 `ROUND STATE change: phase a->b turn c->d in_game ...`，并派发 `phase_changed(old,new)`、`turn_changed`、`game_phase_changed`、`first_cheer_changed`、`event_scene_changed`、`fam_rule_gauge_changed`、`round_state_changed`（后两个/其余均按值真的变化才发）。状态机重置在 `LuaShutdownRuntime`。
- **实测 PID18692，build_v290，12:30:33–12:47:14**：第一局 `phase 0→1` 于 12:31:31（当时 turn=1），之前有 cheer 0→1、gauge 0→1→2→3、turn 0→1→2；12:32:15 `in_game 1→0`。第二局 12:34:46 新开：`phase 1→0, turn 2→0, in_game 0→1, cheer 1→0` 全重置；12:35:09 turn=1；12:45:33 turn=2；12:46:20 turn=3 且 gauge→0；12:46:39 `phase 0→1`（turn=3）；12:46:43 turn=4；12:47:14 `in_game 1→0`。所有事件都触发，无 Lua error/SEH。
- `GetCurrentRoundNumber` 在 `phase=1 turn=2 in_game=false` 时返回 **39**（`GetCurrentGameLevelData` 返回 0）；它不是当前 turn，所以没塞进 `game.state()`（可 `ue.call(game.state().subsystem,"GetCurrentRoundNumber")` 取）。`CurrentTurn` 是局内累计回合数（0→4），新局归零；`first_cheer_done` 每局重置，`FamRuleGauge` 可 0→3 并随回合/结束回落。
- **HUD 对照（用户截图，第三局 12:49:51–12:51:32）**：截图右上显示「等级 1 轮 40」+ `TURN 1/2`。日志：新局 `phase 1→0 turn 4→0`；12:50:32 turn 0→1；12:50:49 phase 0→1；12:51:10 gauge1→2；12:51:32 in_game→0。对应关系：`TURN = turn + 1`；「轮」= `GetCurrentRoundNumber + 1`（39→40）；phase=0 的截图 HUD 显示「等级 1」→ **HUD 等级 = phase + 1**（phase 0..4 → 等级 1..5；phase=1 显示等级2 未单独截图确认）。所以 `phase` 可理解为**等级/关卡阶段**（`phase_changed` 就是等级提升），不是回合数。日志 tick 每 2 秒一次，截图 HUD 可能比日志面板新 0–2 秒。
- 测试脚本 `round_state_test2.lua`（当前唯一 autoRun，每 2s 打印 tick、变化打 `ROUND_STATE2 change`，并测 getter）；`round_state_test.lua` 为第一版对照。分发件在 `dist/v0.29.0_round_state/`。

## v0.28.1：首次对手杯也走 trampoline + 边界验收（Hook 可交付）

- 修复 v0.28.0 的“首次识别对手”缺口：cave 的分类分支原来 `storeRsi(slotOther)` 后直接 `jmp site+6`，绕过 trampoline/静态锁；现在删除该提前跳转并落入 `otherPath`。`stubLen` 192→187。首条命中即 `V281 A #1 side=1 in=10` → `DRINK PRE: side=1 original=10 -> 41 applied=1 errors=0` → `DRINK PRE HOOK: side=1 original=10 lua=41 written=41 preHits=1` → `current=41`，证明首次对手杯可覆盖。
- nil / 原值放行：`V281 A #2 side=0 in=12`（返回 nil）→ `DRINK PRE HOOK: side=0 original=12 lua=12 written=12 preHits=2`，回调执行但不改值。
- 两回调链式（`before_drink` + 旧名 `drink_before`）：`V281 A #3 side=1 in=5`(返回6) → `V281 B step=3 side=1 in=6`(返回8) → `DRINK PRE: side=1 original=5 -> 8 applied=2 errors=0` → `written=8 current=8 preHits=3`。
- 回调抛错自动移除：`V281 A #4` 抛 `V281 deliberate callback error` → 记录 1 条 `LUA: error: before_drink: ...`（pcall 捕获）→ 同次 `V281 B step=4 side=0 in=5` 仍执行 → `DRINK PRE: side=0 original=5 -> 5 applied=0 errors=1` → `written=5 preHits=4`。之后 12 次命中（preHits 5→16，12:12:12–12:14:43）只有 `V281 B step=4 ...`，没有新的 `V281 A #`，没有新的 error，且 `original==lua==written` → A 被移除、B 继续工作。测试脚本的 `step` 只在 A 中自增，A 移除后标号停在 4，所以“step5”在日志里就是只剩 `V281 B step=4` 的阶段，不是 hook 卡住。
- 全程无 SEH、无 lua busy；唯一一条 Lua error 是故意触发且被 `lua_pcall` 捕获的。仍未实测：静态 lock 与 trampoline 同时开启的优先级、25ms busy 回退、卸载瞬间在途调用（均有代码逻辑/已有 v0.27 行为兜底）。
- 实测 PID18692，build_v281，脚本 `drink_override_v281_test.lua`（当前配置仅它=1，且 A 已被移除、B 返回 nil，可当普通日志脚本或关掉）。分发件在 `dist/v0.28.1_hook_override_complete/`。

## v0.28.0：写入前动态 Lua 覆盖（before_drink / drink_before trampoline）

- 新增 `dll/src/drink_pre_thunk.asm`（CMake 开启 `ASM_MASM` 并加入 Overlay target）。cave 的 other/player 路径在保存 original 后 `call qword ptr [rip+disp32]` 到 `LuaDrinkPreThunkOther/Player`：入口保存 rdx/rcx → 设 `ecx=side, edx=original`；公共段保存 r8/r9/r10/r11/rbx 与 xmm0–xmm5、`and rsp,-16`，调 `LuaDrinkPreValue(side, original)`，还原所有寄存器并 `ret`；只有 EAX 被返回值替换。Win64 ABI、任意栈对齐.
- cave 新数据槽：`+0x330/+0x338` = 两个 thunk 绝对地址（u64，call [rip] 用）；`+0x340/+0x344` = 返回的 Lua 值（i32 诊断）；`+0x348` = trampoline 命中计数（u32）。`InstallDrinkHook` stubLen 192 bytes；静态 lock 仍在 trampoline 之后检查，故 lock 开启时优先级更高。
- `extern "C" LuaDrinkPreValue` 在 game thread（真正执行写酒量指令的线程）运行。按注册顺序枚举 `pgst.on_event("before_drink", fn)` 与旧名 `"drink_before"` 的回调；`fn(side, candidate)` 返回整数/浮点数字则替换候选（夹到 0..9999），nil/不返回/非数字保持不变，最后数字生效。`drink` 仍然只在写入后由 Present 线程派发（`LuaNotifyDrinkFromPresent`），`drink_before` 不再由 Present 派发。
- 线程安全：新增 `std::recursive_timed_mutex g_luaApiMutex`，所有 Lua 入口（run/draw/timers/events/console/start/stop/init/shutdown/texture release/input releases/DrawLuaControls，以及 HookedPresent 的事件与“是否需要 Lua 帧”判断）都加锁。hook 只 `try_lock_for(25ms)`，拿不到锁就原值放行并记 `DRINK PRE: lua busy -> passthrough`，不会死锁 game thread。**回调在游戏线程、无 ImGui 帧，`ui.*` 被包裹函数拒绝并抛 Lua error（可 pcall）**，避免踩渲染线程的 ImGui context。
- **实测 PID18692，build_v280，12:03:24–12:04:24，脚本 `before_drink_override_test.lua`**：`DRINK PRE: side=0 original=2 -> 7 applied=1 errors=0`（tid=19796=game）→ `DRINK PRE HOOK: side=0 original=2 lua=7 written=7 preHits=1`（tid=12632=render）→ `OVERRIDE AFTER drink side=0 current=7`。后续 `original=8→7`、`original=17→7`；对手 `original=5→9`、`original=19→9`、`written=9`、`drink side=1 current=9`。`preHits` 1→5。回调内 `pcall(ui.text)`→`ok=false`，错误为 ui.* 不可用（守卫生效）。无 Lua error/SEH。首次 `preHits=0` 的 `DRINK HOOK HIT` 是首次指针分类路径（v0.27 已有行为），不经过覆盖路径，属预期。
- 限制：`ui.*` 在 before_drink 回调禁用；回调内再调用 `ue.call` 等能力未专门验证（建议只做数值计算/读 `game.*`/`pgst.log`）；若某次拿不到 Lua 锁会跳过覆盖（记日志）；多个脚本同事件按注册顺序链式。
- 当前加载 `build_v280` = v0.28.0，PID18692；`before_drink_override_test.lua=1` 其余脚本 0。该测试脚本会把每一杯写成 7（我方）/9（对方），正式游玩请把返回值改成自己的策略或关掉该脚本.

## v0.27.0：drink_before 原始值快照（Hook 阶段第一步）

- cave 新增 slotOriginalPlayer/Other @ cave+0x328/0x32C；在 side path 的 `cmpByteZero(lock)` 之前 `mov [rip+slot],eax` 保存原始 EAX。原 lock 覆盖逻辑不变，stubLen 156 bytes。
- `HookedPresent` 在 lastval 改变时读取对应 original 槽，先派发 `pgst.on_event("drink_before", fn(side, original))`，再派发原 `drink(side,current)`。
- **只是原始值快照**：回调仍在渲染线程、实际写入已发生，不能改值。动态写入前 Lua 覆盖需后续 trampoline（在 game thread 保存 regs 调 C++），尚未做。
- **实测 PID18692，11:37**：`drink_before side=1 original=0` → `drink side=1 current=0`；`drink_before side=0 original=1` → `drink side=0 current=1`。lockP/lockO=0 时 original==current。脚本 `drink_before_test.lua`；当前仅它=1。
- 当前加载 `build_v270` = v0.27.0，PID18692。

## v0.26.0–v0.26.1：FText 字符串输入 + 空 FString 修复

- `ue.call` 遇 `TextProperty` 参数且传 Lua 字符串时，调用 `UKismetTextLibrary::Conv_StringToText`（通过 `g_kismetTextCdo`，FString@0 → FText return@0x10）构造真实 FText 写入参数缓冲；`TArray<TextProperty>` 元素同样按字符串→FText。
- **时机**：必须等扫描线程发现 `KismetTextLibrary CDO found`（约注入后0.8–2秒）；当帧调用（CDO=0）曾导致 SEH/渲染保护，测试脚本已延迟2.2秒。
- v0.26.1 修复旧 fstring reader：空 FString（Num<=1、Data可能null）现在返回 `""` 而不是 nil。临时 FText 引用未手动减引用（少量泄漏）。
- **v0.26.1 实测（PID18692，11:25:10）**：`Conv_TextToString(...) ok=true equal=true out=你好 FText! 来自 Lua 的字符串`；`Conv_StringToText -> retType=string retValue=同串`；`empty FText input ok=true valueType=string isEmpty=true`；errors=0、SEH=0。脚本 `scripts/ue_ftext_input_test.lua`；当前配置 `ue_ftext_input_test.lua=1`。
- 仍未完成：TArray 内存生命周期、struct/Map/Set字段级解析；FText 仅直接 TextProperty 字符串输入，嵌套 struct 字段未递归。

## v0.25.0：ue.get 类型感知读取

- `ue.get(obj, propName)` 无显式 type 时改走 FFieldClass 分派（与 `ue.call` 输出同一套 `LuaUEPushPropertyValue`）：ArrayProperty→Lua 表（元素按 inner 类型转换；TextProperty元素尝试FText解码；Struct元素raw bytes）；NameProperty→字符串；TextProperty→经 Conv_TextToString；Struct/Map/Set→raw bytes；数值按属性类型→number/bool/address。
- 显式 type 仍覆盖旧行为（u8…f64/bool/ptr/bytes/fstring/name/ftext）。注册的 `ue.get` 现指向新 `LuaUEGetValue`；旧 `LuaUEGet` 保留未注册。
- **实测（PID8856，11:10:53）**：`CurrentPlayerLevel auto=20 (number) explicitU32=20`；`CurrentSkillItems type=table n=5`；`UnlockedSkillItems type=table n=3`；`SkillItemRanks(map) → string len=80`；`auto FText ItemName → string 查验`；`ue_get_test done`。脚本最后对不存在的 `asset.Name` 做 pcall 测试，出现 pcall=false（预期不存在，测试附带行）。
- 当前加载 `build_v250`（PID8856）；配置 `ue_get_test.lua=1` 其余0。TArray 生命周期仍未解决（见 v0.23.1 限制）。

## v0.24.0：progress_changed / mouse_moved / mouse_wheel 事件

- `pgst.on_event("progress_changed", fn)`：每帧把 progress 7 个字段（level,xp,alcohol_max,initial_hand,hand_limit,lp,coins）做 FNV 签名，变化时派发；回调内可 `game.progress()` 取新值。g_progressAddr==0 时跳过。
- `pgst.on_event("mouse_moved", fn)`：游戏窗口前台时每帧 GetCursorPos，与上一帧不同则 `fn(x,y)`；离开前台会重置基准，避免回前台时假跳变。
- `pgst.on_event("mouse_wheel", fn)`：`UiWndProcHook` 在调用 ImGui 之前捕获 `WM_MOUSEWHEEL`，把 `GET_WHEEL_DELTA_WPARAM(wParam)` 累加到 `std::atomic<int> g_luaPendingWheelDelta`，`LuaPollEvents` 每帧 exchange(0) 并派发 `fn(delta)`；负值=向后滚（一般 -120/档）。
- 状态在 `LuaShutdownRuntime` 重置；事件跟现有 on_event 机制一样随 state 清理、异常移除回调。
- **实测（PID8856，10:55–10:58）**：鼠标 moved 204 条 / wheel 120 条；脚本 coins+1/恢复 触发两次 `progress_changed`：`coins=1000` 然后 `coins=999`；`errorLines=0, SEH=0`。第一次1.2秒触发 game.progress nil 是扫描未完成，改500ms×30重试后 attempt=1 成功。测试脚本 `events2_test.lua`，当前配置仅 `events2_test.lua=1`。
- 仍未完成：TArray 生命周期（EXE 导出仅94个、无 FMemory/TArray 符号；TArray 数据来自 UE 私有 pool，不能直接 HeapFree）；返回 TArray 仍只读不释放，输入只保证 const 读取型。下一步可尝试特征码定位 FMemory::Free 或转向写入前 Hook。
- 当前加载 `build_v240` = **v0.24.0**（PID8856）。

## v0.23.1：FName 输入 / FText 读取 / 属性类型

- `ue.fname(text)`：遍历 FNamePool（每个 block 的 2字节 header：bit0 wide、bits6+ len；offset按16位单元推进）构建 string→componentIndex 缓存（当前游戏约10.2万条，约200ms一次），支持 `_N` 编号后缀。`ue.fname("None")→(0,0)`。
- **NameProperty 输入**：`ue.call` 在参数类型为 NameProperty（8字节 = uint32 ComponentIndex + int32 Number）且传入 Lua 字符串时，自动查 FNamePool；TArray<NameProperty>同理。找不到返回 Lua error，不写垃圾。
- `ue.get(obj, propName, "name")` 读 NameProperty 成字符串；`ue.get(...,"ftext")` 通过 KismetTextLibrary::Conv_TextToString 解码 FText；缺字符串表/空值返回 nil。
- `ue.props(obj)` 每项新增 `type` 字段（FFieldClass 名：IntProperty/ArrayProperty/MapProperty/TextProperty/StructProperty…）；`ue.get`/`ue.call` 输出 TArray 的 TextProperty 元素也会尝试 FText 解码。
- **v0.23.1 实测（PID8856，重启后）**：FName lookup entries=102437；props type 显示 Int/Array/Map；`Conv_NameToString("None")→"None"`、`Conv_StringToName("DA_Drink_0010")→"DA_Drink_0010"` 往返相等；真实饮品 `DrinkName` 文本=`地狱味美思`，手牌 `ItemName`=`双杯双饮`/`查验`；TArray ids=5/out XP=125 回归正常；`errorLines=0, SEH=0`。
- **事故/注意**：v0.23.0 用无效 `"None"` 调 `IsDrinkUnlocked` 造成 SEH C0000005（写入/调用不确定的 UFunction 要谨慎）；失败进程渲染被保护禁用需重启。v0.23.1 改用纯 KismetStringLibrary 往返测试。
- **未完成的 TArray 生命周期**：游戏EXE仅94个导出且无 FMemory/TArray 符号，尚未找到可靠 FMemory::Free 入口；TArray 返回值仍不释放（小泄漏，勿每帧大量调用），输入 TArray 仍只保证只读 const 参数安全。下一步需用特征码/符号还原 FMemory::Free 或换用 UE 分配器。
- 当前加载 `build_v231`（PID8856，v0.23.1）；配置 `ue_name_text_test.lua=1` 其余0；源码 `overlay_main.cpp` 同步。

## v0.22.0：`ue.call` 复杂参数（TArray / Out / 类型识别）

- FFieldClass 类型名：`prop+0x8 -> FFieldClass+0x8` 的 FName 索引可读出 `IntProperty/FloatProperty/ArrayProperty/StructProperty/...`；`FArrayProperty.Inner` 在 `prop+0x78`。据此 `ue.call` 不再只按字节大小猜类型，标量按属性类型强制解释（Int→i32、Float→f32、Double→f64、Bool→bool、Object→ptr、Str→FString）。
- **TArray 输入**：`ArrayProperty` 参数接受 Lua 数组，自动构造 TArray header（data/num/max）+ 临时元素缓冲；支持 int/uint/float/double/bool/enum、Object/Class 指针、FString；Struct 元素用原始 bytes字符串；返回/Out TArray 自动变 Lua 表。
- **const ref 修复**：`flags&0x100(OutParm)` 不再一律当输出；有 ConstParm(0x2) 的 const TArray<T>& 属于输入（例：HasAllSkillItems 的 SkillItems）。纯 Out 参数（OutCurrent/OutRequired）自动进 `ue.call` 的第3返回值 out 表；非 const ReferenceParm 当 in/out。
- **签名变化**：`ue.call(obj,"Func",args?,opts?) → ok, ret, outs`；旧 `local ok,ret=ue.call(...)` 兼容。`opts.rettype` 仍用于覆盖 ReturnValue 标量; struct/FText 可按 raw bytes string 输入/输出，不做字段级解析。
- **v0.22.0 实测（PID22232，10:23:12）**：`GetCurrentSkillItemIDs → table n=5 vals=[2,1,1,1,1]`；`GetCurrentSkillItems → 5 objects`；`GetXPProgressInCurrentLevel → ret=nil outs.OutCurrent=125 outs.OutRequired=125`；`GetUnlockedSkillItems →3 objects`；`HasAllSkillItems(unlocked/empty array) → true/true`；`GetDifficulty→0`；`GetCumulativeXPTable(0)→ table n=20 vals=[0,30,...,1372]`；`execute -> OK`。第一次 GetCumulativeXPTable 报错是测试脚本漏传 Difficulty；错误消息 `%zu` 已改 `%d`。
- **已知限制**：TArray输入内存是我们临时分配的，只适合 const 读取型参数（修改/扩容输入数组可能 crash）；TArray返回/Out 的 UE 分配内存尚未析构释放（少量泄漏，勿每帧大量调用）；Map/Set/嵌套容器、FText字段级、FName输入未实现；TArray<Struct> 读为 raw bytes。详见 LUA_API.md。
- 测试脚本 `scripts/ue_complex_test.lua`；当前配置 `ue_complex_test.lua=1` 其余0。已验收运行的是 `build_v220`；分发包内 DLL 是 `build_v221`（同一功能 + `%d` 错误消息格式修正）。

## v0.21.0：Lua `input.*` 键盘/鼠标发送 + 鼠标监听

- 新增 `input.key_down(vk) / key_up(vk) / key_tap(vk[,hold_ms])`，`is_key_down(vk)`，`on_key(vk,fn)`（复用 pgst listener）。
- 新增 `input.mouse_move(x,y) / mouse_down(button) / mouse_up(button) / mouse_click(button[,hold_ms]) / mouse_wheel(notches) / mouse_pos() / is_mouse_down(button) / on_mouse(button,fn)`，`is_foreground()`。
- 发送使用 Win32 `SendInput`（键盘带扫描码、常见扩展键带 KEYEVENTF_EXTENDEDKEY）和 `SetCursorPos`；`key_tap/mouse_click` 把配套松开放入全局 pending-release 队列，每帧在 HookedPresent 开头处理；卸载时 `LuaFlushInputReleases` 强制释放。**安全阀**：key_down/key_tap/mouse_down/mouse_click/mouse_move/wheel 仅在游戏窗口前台时发送，否则返回 false；key_up/mouse_up 始终允许释放。
- 监听使用现有每帧 GetAsyncKeyState 上升沿：`input.on_mouse` 把 button 1/2/3/4/5 映射到 VK_LBUTTON/VK_RBUTTON/VK_MBUTTON/VK_XBUTTON1/VK_XBUTTON2；仍只在游戏窗口前台触发。
- **v0.21.0 实测（PID22232）**：F6→key_down(F9) true→下一帧 LISTEN F9→180ms key_up true；F8→key_tap(F10,100) true→LISTEN F10；F7→mouse_move +40/+20 true→600ms restored 到原坐标；F5→mouse_click(left,80) true→`BUTTON remained ... clicked this button` 7次；on_mouse left 58次 / right 9次；重载后 errorLines0。首次 error 是测试脚本误写 `pgst.on_mouse`（应为 input.on_mouse），已修正。
- **边界**：键盘虚拟键1..255的接口与常见 extended 键已写，但未逐一实测全部键；极短(<1帧)点击可能被轮询漏掉，无按键重复回调；中键/侧键/滚轮/相对移动/鼠标移动事件未单独验证或不支持。详见 LUA_API.md。
- 当前 `input_test.lua=1`，其余脚本0。测试脚本 `scripts/input_test.lua`；只读截图 `notes/v0.21.0_input_test.png`；验收日志 `build_v210/Release/PukeyTrainerOverlay.log`。

## v0.20.0：更多控件 / DrawList 图元

- 新增控件（均为回调式安全包装或纯数值返回）：`ui.selectable(label,selected)`, `ui.radio_button(label,active)`, `ui.tree(label,fn[,default_open])`, `ui.collapsing_header(label,fn[,default_open])`, `ui.child(id,w,h,fn[,border])`, `ui.push_id(id,fn)`, `ui.disabled(bool,fn)`, `ui.drag_int`, `ui.drag_float`, `ui.color_edit`。
- 新增状态查询：`ui.is_item_hovered()`, `ui.is_item_active()`, `ui.is_item_clicked([button])`；`same_line` 支持 offset/spacing。注意 `ui.button()` 是松开触发、`ui.is_item_clicked()` 是按下触发；测试脚本原先把两者合为同一句日志，所以一个点击两条“probe clicked”——不是重复事件 bug。
- DrawList 新增 `ui.draw_triangle_filled`, `ui.draw_triangle`, `ui.draw_polyline`（点表 {x,y}），`ui.with_clip_rect(x1,y1,x2,y2,fn[,intersect])`（自动 PopClipRect；只裁剪 DrawList）。
- 测试脚本 `scripts/widgets_test.lua` 修正：probe 分 press/release 两条文案；disabled 按钮的日志改条件判断；DrawList 示例分两行，第一行独立显示三角/填充三角/折线/闭合方框，第二行专门演示渐变+文字在x+150处裁切。之前粉色矩形盖住三角形是脚本半透明叠加导致，不是图元 bug。
- **v0.20.0 实测（PID22232，build_v200，用户确认完全成功）**：窗口正常显示，`widgets_test.lua loaded, 0.20.0-lua`；日志 `color` 连续调节（09:52）、radio=1/2/3、child_checkbox true/false、child_button clicked、push_id groupA/B/999 三个同名按钮分别命中、probe press/release 各一条、disabled true/false 切换、`errorLines=0`。drag_int/drag_float 已实测可拖（合计227条日志；是数字框无滑轨）。随后把测试脚本的 Int 改为 `slider_int`，出现轨道+滑块并产生99条 `widgets_test slider_int=...` 日志（10:01:57，拖到100）；Float 保留 drag_float 对照。用户确认测试完全成功后已卸载（当前未加载 mod）。
- 修正 `ui.disabled` 文案：之前日志 `disabled_button clicked (unexpected)` 是在复选框关闭时点击，所以允许点击是正常的；新版会写 `(enabled, expected)`，只有 S.disable==true 时被点才标 BUG。

## v0.19.0：image_button 点击修复 + 主UI自适应宽度

- **image_button 点击无效修复**：之前每帧 `++g_luaImageButtonSeq` 生成新 `##pgst_imgbtn_N`，按下与松开跨帧 ID 不同，ImGui 永远不判 clicked。现在默认用 `lua_getstack` 的 `short_src:currentline` 生成**跨帧稳定 ID**；可选第4参数 `str_id` 供同一行多个按钮。
- **主UI自适应宽度**：`SetNextWindowSizeConstraints` 从固定430..620改为 `minWidth=360`、`maxWidth=max(360,DisplaySize.x-36)`，仍用 AlwaysAutoResize 按当前tab内容自然宽增缩；顶部 `Insert 隐藏` 从 `SameLine(GetWindowWidth()-hintW-padding)`（旧宽度反馈导致宽度只会增不会缩）改成自然接在同一行；`TextWrapped` 全部改为 `MainTextWrapped`，用 `clamp(DisplaySize.x-100,280,620)` 的固定最大换行宽度，内容自然长度可撑开/缩回窗口。新增 `MAINUI: activeTab=N width=...` 变化日志。
- **v0.19.0 实测（PID22232）**：`MAINUI: activeTab=0 width=437.0` → `activeTab=4 width=510.0`（脚本页，再次布局511）→ `activeTab=5 width=497.0` → `activeTab=3 width=360.0` → `activeTab=4 width=511.0`（可增可缩）。`image_test.lua` 手动执行 → 用户点击图片按钮 → 日志多次 `LUA: image_test image_button clicked`（09:47:09/12/13/14 及之后）；`errorLines=0`。只读截图确认图片按钮生效与脚本页510px宽度。当前 Public [scripts] 全部=0（用户测试后关闭自动执行）。

## v0.18.0：Lua 图片/纹理

- 新增 `ui.load_image(path) → integer id|nil`：Windows WIC 解码（PNG/JPG/BMP/GIF 等）为 32bpp RGBA → D3D11 `ID3D11Texture2D` (IMMUTABLE) + `ID3D11ShaderResourceView`；同路径缓存 id；失败写日志并返回 nil。CMake 新增 `windowscodecs ole32` 链接。
- 新增 `ui.image(id[,w[,h]])`（普通布局）、`ui.image_button(id,w,h)→clicked`、`ui.draw_image(id,x,y,w,h[,r,g,b,a[,rounding]])`（DrawList 绝对坐标；tint/alpha + AddImageRounded 圆角）、`ui.image_size(id)→w,h`。
- 纹理 SRV 缓存到卸载；`ShutdownImGuiForUnload` 在 `ImGui_ImplDX11_Shutdown`/Release 设备前先 `LuaReleaseTextures()`。
- **实测 v0.18.0（PID22232，2026-12-26 09:37）**：`loaded image ...test_banner.png 480x200 id=1`，`image_test load=true id=1 missing_is_nil=true cache_same_id=true size=480x200 version=0.18.0-lua`，`execute -> OK`，`errorLines=0`。只读截图确认：PNG 实际显示、draw_image 圆角缩放、ui.image 原始尺寸、tint/alpha 绘制生效、image_button 外观。点击回传尚未有日志（未点击）。`image_test.lua=1` 其余脚本0。
- 测试资源/脚本：`scripts/image_test.lua`、`scripts/assets/test_banner.png`；Public 同步到 `assets\test_banner.png`。截图 `notes/v0.18.0_image_test.png`。

## v0.17.0：Lua 自定义字体

- 新增 `ui.load_font(path[,size[,cjk]])`：运行中用 ImGui 1.93 动态字体图集 `AddFontFromFileTTF` 加载 TTF/TTC；默认18px、CJK 全字符范围，返回 lightuserdata 字体句柄（同 path+size+cjk 缓存）。路径先 UTF8→wide 检查存在，再转 ACP 给 ImGui。
- 新增 `ui.with_font(font,size,fn)`：`ImGui::PushFont(font,size)` → pcall(fn) → 无论异常都 `ImGui::PopFont()`；`size=0` 保持当前字号；异常通过 LuaLogError 记录。
- 新增 `ui.current_font()` 与 `ui.set_default_font(font_or_nil)`。
- 实测 v0.17.0 PID10796：`font_test.lua` 加载 `C:\Windows\Fonts\msyhbd.ttc` 20 → 日志 `loaded font ... font=000001D1A1D00450`, `bold_load=true`, `on_draw registered`, `execute -> OK`, `autoFailed=0`；只读截图确认粗体26的中英文正常显示、with_font(bold,0)正常、之后恢复默认字体；`errorLines=0`，游戏继续正常扫描（后续日志仍有 scan）。
- 当前自动运行 `font_test.lua=1`，其余脚本=0；测试脚本 `pukey-trainer/scripts/font_test.lua`；截图 `notes/v0.17.0_font_test.png`。

## v0.15.0–v0.16.0：事件 / Hotkey / UI 排版 / require 模块

- v0.15.0 新增 `pgst.on_event(name,fn)`：
  - `drink` → fn(side, current)（在酒量写入 Hook命中、写入后触发）
  - `cups_ready` / `cups_lost` → fn()（g_cupsDisplayReady 状态切换）
  - `hand_changed` → fn(count)（每帧手牌 TArray 内容签名变化）
  - `pgst.on_key(vk,fn)` 仅游戏窗口前台时的按键上升沿回调 fn(vk)（F8=0x77）
  - 事件/热键随脚本 state 清理；隐藏原版 UI 后，Hook 的渲染条件加入 Lua 活跃检查，timers/events/on_key 仍继续跑。
- **v0.15.0 实测日志确认**：`cups_ready` 触发；`drink side=1 current=99`、`drink side=0 current=5`；`cups_lost` 紧随；F8 多次触发 `on_key vk=0x77`；无 Lua error。
- v0.16.0 新增 UI 排版 API：`ui.cursor_screen_pos()` / `ui.set_cursor_screen_pos(x,y)` / `ui.dummy(w,h)` / `ui.available_size()`；重写 `draw_demo.lua`：先 `cursor_screen_pos`+`available_size` 画渐变标题卡，再 `dummy` 占位，最后普通 `text/button`，只读截图确认不再重叠。
- v0.16.0 `package.path` 自动包含 `C:\Users\Public\PGSTMod\?.lua`、`?/init.lua`、`lib\?.lua`、`lib\?/init.lua`；已把 `inspect.lua`、`dkjson.lua` 放入 `C:\Users\Public\PGSTMod\lib\`。日志确认 `require inspect=true dkjson=true`，inspect 表内容与 dkjson.encode JSON 输出正确。
- v0.16.0 的 `hand_changed` 验收：首次因 PlayerProgressSubsystem 扫描晚到而没测到；把 `modules_test.lua` 改成每400ms重试后，00:07:04 重扫日志：`hand before=5 ids=2,1,1,1,1` → `hand_set same -> 5` → `EVENT hand_changed count=5`；随后游戏中手牌变化触发 count=6/3/2/1/2 等事件；`errorLines=0`。
- 当前加载：`dll/build_v160/Release/PukeyTrainerOverlay.dll`（PID10796）。Public 当前[scripts]（用户测试后）：demo=0, draw_demo=0, events_test=0, ue_test=0, modules_test=0（全部默认不自动执行）。

## v0.14.0：`ue.call` 通用调用 + 顶部标签顺序

- 新增 `ue.call(obj, "FuncName", argsTable?, opts?) -> ok, ret`：读 UFunction 参数 FProperty 布局，自动 pack 标量（1/2/4/8字节整数、bool、float/double 由 Lua 值或 `{value=...,type="i32"}` 指定）与 FString 输入参数；调用 `CallObjectUFunction`，读 ReturnValue 返回；opts `{rettype="f32"}` 可指定返回类型。只支持标量输入/返回值；struct、FText、TArray 等复杂参数先用 `ue.call_raw` 手工组缓冲。
- 新增 `ue.get_function` 别名（`function` 是 Lua 保留字，原先只能 `ue["function"]`）。
- 顶部标签顺序按要求改为：**酒量 | 酒透视 | 手牌 | 成长 | 脚本 | 杂项**（脚本在杂项前）。
- 验收（v0.14.0, PID10796, 截图为只读查看）：`ue.call GetSkillRank {1} -> ok=true ret=0`、`ue.call SetSkillRank {1,0} -> ok=true ret=nil`、再次 `GetSkillRank -> ok=true ret=0`、`get_function alias=140651078477120`，`errorLines=0`。截图 `notes/v0.14.0_tabs_order_ue_call.png` 显示新标签顺序与 ue_test 日志。
- `ue_test.lua` 添加了 ue.call 三组测试，改 Public 后已重跑成功（PID10796）；Public 当前 [scripts]：demo=0, draw_demo=0, ue_test=1。

## v0.13.0：Lua `ue.*` 通用反射首版

- 新增 `ue.name / ue.class_name / ue.class / ue.find / ue.props / ue.get / ue.set / ue.functions / ue."function" / ue.call_raw`。
- `ue.find` 直接遍历 GObjects（大小写不敏感子串），`ue.props`沿Super链遍历FField链（名字/ offset / size / flags / class），`ue.get/set` 可按类型读写标量，`ue.functions` 列UFunction，`ue.call_raw` 通过 vtable[74] ProcessEvent 调用。
- **Lua 关键字坑**：`function` 是保留字，调用必须写 `ue["function"](obj,"GetSkillRank")`（不能 `ue.function`）。
- 实机 ue_test 日志（PID10796）：`find PlayerProgressSubsystem count=4` → 正确筛出 `BCS_PlayerProgressSubsystem_2147482475`；`props=57`；`get level=20 (off=24C size=4) coins=999`；`set same level ok=true`；`CurrentSkillItems off=300 data=... n=5`；`functions=141`；`function GetSkillRank=...`；`call_raw GetSkillRank(1) ok=true ret=0`（raw0=Lv.1）；`find DA_SkillItemV2 count=3`（前3是Package，需要按class筛）。
- v0.14.0 已补 `ue.call` 基础参数打包（标量/FString input + scalar ReturnValue）；仍不支持 struct/FText/TArray 自动打包及多 Out 参数。尚未做 events/hook、图片/字体。
- 测试脚本：`pukey-trainer/scripts/ue_test.lua`、`draw_demo.lua`；Public 目录三份脚本，当前 ini（v0.14 验收后）：demo.lua=0, draw_demo.lua=0, ue_test.lua=1。

## v0.12.0：Lua DrawList / Style / 定时器

- 新增 `ui.draw_line / draw_rect / draw_rect_filled / draw_rect_gradient / draw_circle / draw_circle_filled / draw_text / text_size / window_rect`（内部用当前 ImGui window 的 DrawList，绝对屏幕坐标）。
- 新增 `ui.style_color(nameOrIndex,r,g,b,a)` / `ui.style_var(name,value)`，直接修改全局 ImGui Style，可改变包括原版面板和 Lua 窗口在内的整体观感。
- 新增 `pgst.after(ms,fn)`、`pgst.every(ms,fn)`、`pgst.cancel(id)`、`pgst.key_down(vk)`；timer 绑定所属 Lua state，停止/重载脚本时自动清理其 on_draw 回调和 timers；出错自动移除该 timer。
- 验收日志：v0.12.0 注入 PID10796 → `draw_demo.lua -> OK`（scripts=2 autoStarted=1）；`draw_demo timer tick 1/2/3`、`after 800ms fired`、`timer canceled=true`；用户点 DrawList 演示按钮 3 次，`button clicked, ticks=3`；`errorLines=0`。
- 测试脚本：`C:\Users\Public\PGSTMod\draw_demo.lua`（同时在 `pukey-trainer/scripts/draw_demo.lua`）。为了测试 ini 之中 `draw_demo.lua=1`；demo.lua=0。测试完若要恢复默认不执行，取消勾选或改回0再重新扫描。

## v0.11.x：Public 同目录、脚本管理、启动自动执行

- **一个公用文件夹**：`C:\Users\Public\PGSTMod\`。里面同时放参数 `config.ini` 和 `*.lua` 脚本；脚本目录跟随配置路径的父目录（可在杂项改自定义配置路径）。旧 `C:\Users\Public\PGSTMod_config.ini` 已不再使用。
- 注入/重新扫描：扫描同目录 `*.lua`（按文件名排序）；读 `config.ini` 的 `[scripts]` 段，每行 `文件名=0/1`；**新脚本默认0=启动不执行**。若 ini 里提到不存在的 Lua 文件，会自动从 ini 删除该行并写回（其他参数保留）。
- 新脚本默认会被自动加入 `[scripts]` 并写 `=0`。脚本列表/控制区在 `脚本` 页：每脚本一行，状态（运行中/已停止/出错）、`启动自动执行` checkbox（改后立即写回 ini）、`执行` / `停止` / `重载` 三个按钮。
- 每脚本**独立 lua_State**。`执行`=新 state 运行磁盘上的脚本；`停止`=移除该 state 的 on_draw 回调并 lua_close，窗口消失，若原版UI被隐藏会恢复显示；`重载`=Stop 后重新读文件执行。
- 顶部 `重新扫描脚本`（先停止全部，再读目录+ini，只自动执行 `=1` 的脚本）、`全部停止`、`清空输出`；保留控制台输入/输出。
- `SaveTrainerConfig` 在末尾写 `[scripts]`；`LoadTrainerConfig` 会同步 autoRun checkbox（不启动脚本）；勾选 checkbox 时只更新 ini 的 `[scripts]` 段，不会覆盖其他参数。
- 验收：`scripts=1 autoStarted=0 autoFailed=0 added=1`（默认不跑）；手动执行/停止/重载成功；勾选后 ini 变 `demo.lua=1`，重新扫描自动执行；不存在的 `demo - 副本.lua=1` 被删 `removedMissing=1`；再次注入 `autoStarted=1 autoFailed=0`，demo 自动运行并显示 Lua Demo。
- 调试日志：`LUA: runtime initialized ... scripts=%zu autoStarted=%d ... removedMissing=%d`、`LUA: execute NAME -> OK`、`LUA: stop NAME`、`LUA: [scripts] section written`。

## v0.10.x：Lua 5.5.1 脚本引擎基础版

- Lua 5.5.1 源码从 `vendor/lua-5.5.1/src` 编成静态库 `PukeyLua.lib` 编进 DLL（CMake 用 C 语言编译，排除 `lua.c/luac.c`）。
- 脚本目录：*(v0.10 旧逻辑，v0.11 已改为 Public 同目录)* 原 DLL 同级 `scripts\*.lua` 自动执行；现由 v0.11 的每脚本状态/开关取代。
- 已绑定：`pgst.*`（log / on_draw / version / main_visible / scripts_dir / now）、`mem.*`（全部整型/浮点/字符串读写、原始字节、多级指针、VirtualAlloc、AOB 扫描）、`game.*`（酒量/成长/杯子/手牌/酒诡状态）、`ui.*`（独立 ImGui 窗口 + 常用控件）。
- 原版主UI隐藏后，只要还有 Lua `on_draw` 窗口，WndProc 仍转发输入给 ImGui；v0.10.1修复此前 `g_showOverlay=false` 导致 Lua 窗口可见但按钮全部失效的问题。
- Lua 窗口标题曾误显示为 `PGSTLua`，已改为 `title###pgst_lua_<id>`（v0.10.1）。
- 实机验证：`Lua 5.5.1` 初始化、`demo.lua -> OK`、`smoke: skills=18 hand=5 mem.MZ=23117 (0x5A4D)`、独立 `PGST Mod · Lua Demo` 窗口渲染并可点击。
- 完整API文档与示例：仓库根 `pukey-trainer/LUA_API.md`；示例 `scripts/demo.lua`。
- 尚未实现（后续）：`ue.*` 通用反射/任意UFunction、事件/定时器/hook、ImGui style+DrawList、脚本独立沙箱/超时。

## v0.9.6–v0.9.9：分页主界面 + 配置文件（全参数快照）

- 主窗口标题行下方改为顶部标签栏：**酒量 | 酒透视 | 手牌 | 成长 | 杂项**。切换标签只显示当前页；顶部标签栏固定不滚动。
- `酒量`：YOU/FEMME 酒量和上限输入+锁定。
- `酒透视`：左/中/右度数、独立指示器、绿色透视框、强制已查验开关。
- `手牌`：当前手牌替换/添加/删除 + `酒诡解锁 / 卡等级`。这个页内容可能很长，只有该标签页内部有滚动区（`ImGui::BeginChild`），不带动整个主窗口和顶部标签。
- `成长`：等级、总经验、醉酒度上限、初始手牌数、手牌上限、剩余生命、硬币。
- `杂项`：配置文件路径输入框、`保存配置`、`读取配置`、`默认路径`、`恢复默认`、`卸载 PGST Mod`。
- 配置默认路径：**`C:\Users\Public\PGSTMod\config.ini`**（v0.11 起；旧 `PGSTMod_config.ini` 已废弃）。`C:\` 根目录对游戏进程无写权限（`CreateFileW err=5`），所以放在同为 C 盘、普通用户可写的 Public 目录；输入框可改成任意自定义路径（保存时自动创建父目录）。
- 配置格式是简单 UTF-8 `key=value` 文本。**v0.9.9 起保存所有参数**：
  - UI 状态：`show_indicator/show_esp/force_inspect`，两侧 `you_*/femme_*` 的 cur/max/lock，`cup0..2` 值与 hold，成长7项值与 hold；
  - 18张酒诡：`skill_<id>=0..4`（0=未解锁，1..4=Lv.1/2/3/MAX，映射见下）；
  - 当前手牌：`hand_num=N`，`hand_0..hand_{N-1}` 为卡牌 SkillID（保留顺序，可重复）。
- 保存前若某些标签页没打开过：侧边酒量用 `LoadStatus` 从实时状态填；杯子/成长未锁定的输入也从实时值填，避免写0。
- `读取配置`：先应用 UI 开关/输入/锁定；对 `skill_*` 有差异的ID调用 `SetSkillStateById`（0移出解锁列表+清零等）；若存在 `hand_num`，先逐个 `RemoveCurrentHandSlot(0)` 清空当前手牌，再按 `hand_i` 的ID用 `AddCurrentHandCard` 重建。旧配置没有这些键则跳过。
- 实测（v0.9.9）：保存 `bytes=748`，尾部有18个 `skill_*`、`hand_num=2 hand_0=1 hand_1=3`；读取日志 `CONFIG: load ok keys=53 skillsSeen=18 skillsChanged=5 skillsFailed=0 hand=0/0`（首次/空手牌）；再验证非空：有人手牌临时加到4张后读取，日志显示逐张 remove 4张再 add id1、id3，最终 `CONFIG: hand restore wanted=2 restored=2`、`CONFIG: load ok ... hand=2/2`。
- 注意：读取配置现在会**改写游戏状态**（酒诡解锁/等级与当前手牌），不仅是修改器 UI。读取后会 `RefreshHandUI`。

## v0.9.x：酒诡图鉴 / 卡等级 / 中文名

主面板顶部“当前手牌”下新增折叠区 **`酒诡解锁 / 卡等级`**。展开后列出18张酒诡的中文名与一个 **5选项**下拉：

`未解锁 / Lv.1 / Lv.2 / Lv.3 / Lv.MAX`

### 底层对应关系（已实测）

| 显示 | `GetSkillRank` 原始值 | 是否在 `UnlockedSkillItems` |
|---|---:|---|
| 未解锁 | — | 否 |
| Lv.1（刚解锁） | `0` | 是 |
| Lv.2 | `1` | 是 |
| Lv.3 | `2` | 是 |
| Lv.MAX（游戏详情页里显示 `???` 的那档） | `3` | 是 |

- **0基映射**：`SetSkillRank(id,4)` 会被游戏夹回3；v0.9.3 之前曾误把 raw rank 直接当等级显示，已改。
- `未解锁`：把对应资产从 `UnlockedSkillItems` 数组移除，并 `SetSkillRank(id,0)`；随后调用 `RefreshHandUI()`（Notify + SyncHandCards）推给游戏 UI。v0.9.4 的“选未解锁却显示Lv.1”是 UI 的 `if(state<1)state=1` bug，v0.9.5 已删掉，现在正确显示 `未解锁`。
- `Lv.1 / Lv.2 / Lv.3 / Lv.MAX`：确保该资产在 `UnlockedSkillItems` 中，再写 raw rank `0 / 1 / 2 / 3`。
- 顶部只保留 **`全部 Lv.MAX`** 按钮（全部解锁并设 raw rank3）。**`解锁全部` 按钮已按要求移除**。

### 解锁原理（重要）

`SetSkillRank` **只改等级，不会把卡加入 UnlockedSkillItems**（实测：rank 读回1，但 `IsSkillItemUnlocked=0`、`unlockedArray=0`）。

真正解锁用了一个借槽办法：
1. 保存 `CurrentSkillItems`（PP+0x300）的原 TArray 头；
2. 先清空 `UnlockedSkillItems`（PP+0x2F0）防止重分配悬空，再把原 Unlocked 的 `{data,num,max}` 临时放进 `CurrentSkillItems` 槽；
3. 对缺少的每张卡调用游戏自己的 `AddCurrentSkillItemAllowOverLimit(SourceSkillItem=该资产)`，让**游戏分配器**把数组扩到18；
4. 把长大后的 TArray 头放回 `UnlockedSkillItems`，并把原 `CurrentSkillItems` 头原样还原（字节级恢复）；
5. `NotifyCurrentSkillItemsRearranged` + `SyncHandCards({data,num,max})` 推送 UI。
- 实测：`append unlocked requested=15 oldNum=3 newNum=18 putU=1 restoreCurrent=1`，`sampleIsUnlocked=1`；游戏“酒诡”页全部卡面翻开并带 NEW，`IsSkillItemUnlocked` 返回1。
- 用后已恢复 `CurrentSkillItems`，当前手牌数0（之前手牌都已用过）。

### 中文名

- 已解锁卡的 `SkillDataItemName` FText 用 `KismetTextLibrary.Conv_TextToString` 动态转换，实测得到：查验 / 双杯双饮 / 冷静。
- 未拥有卡的 FText 返回 `<MISSING STRING TABLE ENTRY>`，用社区卡牌名 fallback：恶魔的祝福 / 错乱之钟 / 破杯碎局 / 兴奋剂 / 天堂地狱 / 呕吐之吻 / 重置枪一饮 / 恶魔之肝 Lv.1~MAX / 烂醉 Lv.1~MAX。
- 当前实现按 SkillID 缓存中文名；显示 `中文名 (ID n)` 的形式。

## 当前手牌（v0.8.1/v0.8.2 已有）

- 顶部 `当前手牌（N 张 / 容量 M）`；`容量` 是 TArray Max（22），不是玩家成长里的“手牌上限”。
- 每行：`#序号 中文名 (ID n)` 下拉 → **替换**该槽位；右侧 `删` 小按钮 → `RemoveCurrentSkillItem(槽位确切资产指针)`；底部 `＋ 添加一张手牌…` → `AddCurrentSkillItemAllowOverLimit`。
- 替换/添加后：`NotifyCurrentSkillItemsRearranged` + `SyncHandCards(TArray)` 立即刷新画面。
- `SyncHandCards` 的 `HandItems` 是16字节 by-value TArray，**不能传 nullptr**（v0.8.0 曾 access violation C0000005，已修）。
- 真实手牌数组：`BCS_PlayerProgressSubsystem + 0x300` 的 `TArray<BCS_SkillItemDataAsset*>`；不是 `MainGame+0x1F0 PlayerDrinkHand`（饮品手牌）也不是 `BCS_SkillItem` actor（0）。

## 其他功能（v0.7.0及以前）

- 对局 YOU / FEMME 当前酒量、上限输入+锁定；Hook + 自动扫描。
- 酒透视：左/中/右输入+锁定、顶部指示器、绿框（仅恰好3只杯时显示）。
- `强制已查验`：`BCS_Glass::OpenToPlayer` 让游戏显示真实度数。
- 玩家成长：等级、总经验、醉酒度上限、初始手牌数、手牌上限、剩余生命、硬币。
- 改名 PGST Mod；底部 `卸载 PGST Mod` 真卸载（恢复 Present vtable、酒杯Hook、WndProc，停 scanner，销毁ImGui，worker 1.5s后 FreeLibraryAndExitThread）。
- 卸载不还原已写入数值。

## 关键 UFunction 签名

- `GetSkillRank(SkillItemID:int32) -> ReturnValue:int32`
- `SetSkillRank(SkillItemID:int32, NewRank:int32)`（void，raw 0..3）
- `IsSkillItemUnlocked(SkillItem:ptr) -> bool`
- `NotifyCurrentSkillItemsRearranged()`（无参）
- `SyncHandCards(HandItems:TArray size16)`（by-value；传 `{data,num,max}`）
- `AddCurrentSkillItemAllowOverLimit(SourceSkillItem:ptr)`、`RemoveCurrentSkillItem(SkillItem:ptr)`、`ReplaceCurrentSkillItem(Old,New)`
- `GetMaxSkillRank()`（静态库，返回 int32；结合 SetSkillRank(4)->readback3 可知最大 raw 为3）
- `Conv_TextToString(InText:FText 0x10, ReturnValue:FString {wchar_t* data,int32 num,int32 max})`
- `BCS_Glass::OpenToPlayer` — vtable[74] ProcessEvent，params `{bool bUseSkillEffect=false; pad[7]; void* SkillEffectFlipbook=0;}`

## 当前运行位置

- 当前游戏进程 PID 10796（base `7FF75DE20000`；重启会变）
- 当前加载：`dll/build_v270/Release/PukeyTrainerOverlay.dll` = **v0.27.0**
- 日志：`dll/build_v270/Release/PukeyTrainerOverlay.log`
- 配置：`C:\Users\Public\PGSTMod\config.ini`
- 当前截图：`notes/v0.10.1_lua_window.png`、`notes/v0.10.1_lua_script_tab.png`（v0.10）；v0.11.1 新截图 `notes/v0.11.1_lua_scripts_management.png`
- 旧版：`dist/v0.8.1_hand_editor/`、`dist/v0.8.2_hand_add_remove/`、`dist/v0.7.1_unload_rename/` 等。
- v0.8.2 手牌添/删已经用户实测：`add id=4 num=9->10`、`add id=3 num=12->13`、`remove slot=16 num=17->16`，`sync=1`。
