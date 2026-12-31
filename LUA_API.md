# PGST Mod Lua 5.5.1 — v0.31.8（原生 MP3 音频 + 起始秒/seek + A8 新杯过滤 + 3D 图片 + ESP + …）

Lua 5.5.1 已编入 `PukeyTrainerOverlay.dll`（源码在 `vendor/lua-5.5.1`）。
**参数和脚本同目录：`C:\Users\Public\PGSTMod\`**（可在“杂项”的配置路径输入框改成自定义路径；脚本目录跟随该 ini 的父目录）。
- 参数文件：`C:\Users\Public\PGSTMod\config.ini`
- 脚本文件：同目录下 `*.lua`，例如 `C:\Users\Public\PGSTMod\demo.lua`
- 注入/重新扫描时按文件名排序扫描全部脚本；**新发现脚本默认 `autoRun=0`，不执行**
- ini 的 `[scripts]` 段记录每个脚本的启动自动执行标志：
  ```ini
  [scripts]
  demo.lua=0
  ```
  `0`=不自动执行（默认），`1`=注入时自动执行。若 ini 里提到了不存在的 `.lua` 文件名，重新扫描时会自动把该条从 ini 中删除（其他参数保留）。
- 每个脚本是**独立 Lua state**。`脚本` 标签页每行有：状态（运行中/已停止/出错）、`启动自动执行`（直接写回 ini）、`执行`、`停止`、`重载`。
  - 执行：新建 state，读取磁盘上的当前文件并运行
  - 停止：移除该 state 的 `on_draw` 回调，关闭 state，窗口消失；若原版UI被它隐藏则恢复显示
  - 重载：停止后重新读取文件并执行
- 顶部还有 `重新扫描脚本`（会停止全部、重新读目录和 ini，再执行 autoRun=1 的脚本）、`全部停止`、`清空输出`。
- `print` / `pgst.log` 输出到 `脚本` 页的输出区及 `PukeyTrainerOverlay.log`。
- `package.path` 自动加入脚本目录与其 `lib\` 子目录；可直接 `require("inspect")`、`require("dkjson")` 或 `require("lib.xxx")`（需要文件已在 `C:\Users\Public\PGSTMod\lib\`）。
- 实机验收（2026-12-25）：默认 demo autoRun=0 不执行；手动执行/停止/重载成功；勾选后 ini 写 `demo.lua=1` 且重新扫描自动启动；不存在的 `demo - 副本.lua=1` 被自动从 ini 移除，`removedMissing=1`；`demo.lua=1` 时重新注入 `autoStarted=1 autoFailed=0`。

## 示例

```lua
pgst.log("loaded " .. _VERSION)
local clicks = 0
pgst.on_draw(function()
  ui.window("my_win", "My Lua Window", function()
    clicks = clicks + 1
    ui.text("Hello from Lua")
    local y = game.you()
    if y then
      ui.text(string.format("YOU %d / %d (%.0f%%)", y.current, y.max, y.pct * 100))
    end
    if ui.button("摸一下") then
      pgst.log("clicked " .. clicks)
      game.set_current("you", math.max(0, y.max - 1))
    end
    -- 完全隐藏原版 PGST Mod 主面板，只留下 Lua 自己的 ImGui 窗口
    if ui.button("隐藏原版UI") then pgst.set_main_visible(false) end
  end, { x = 500, y = 120, w = 410, h = 230 })
end)
```

完整可运行示例见 `C:\Users\Public\PGSTMod\demo.lua`（发行包内 `scripts\demo.lua` 是同一份，可复制过去）。

> 设计：`on_draw` 的 Lua 函数每帧在 ImGui 帧内、原版主面板绘制之后执行；`ui.window` 一次调用内部
> `Begin -> pcall(callback) -> End`，所以脚本出错也不会把 ImGui 窗口栈泄漏。
> 原版主面板隐藏后，只要还有 `on_draw` 窗口，`WndProc` 仍然把鼠标/键盘交给 ImGui（v0.10.1 修复）。

## 当前已实现 API（第一版 foundation）

### `pgst.*`
- `pgst.log(...)` / `print(...)` — 输出到脚本控制台+日志
- `pgst.on_draw(fn)` — 注册每帧绘制/逻辑回调（`pgst.on_tick` 目前同义）
- `pgst.version()` → `"0.28.0-lua"`
- `pgst.set_main_visible(bool)` / `pgst.get_main_visible()` — 隐藏/恢复原版 PGST Mod 主面板
- `pgst.scripts_dir()`、`pgst.now()`（GetTickCount64 ms）
- `pgst.after(ms, fn)` → timerId：一次性定时器；`pgst.every(ms, fn)` → timerId：周期定时器（1ms..24h）；`pgst.cancel(timerId)` → bool
- `pgst.key_down(vk)` → bool（GetAsyncKeyState；vk 用 Win32 虚拟键码，例如 0x70=F1）
- `pgst.on_key(vk, fn)` — 仅游戏窗口在前台时，按键从抬起→按下的上升沿回调 `fn(vk)`（每帧轮询；F8=0x77）。绑定会自动随脚本停止/重载清除。
- `pgst.on_event(name, fn)` — 事件回调；已实现事件：
  - `"drink"`：酒量写入 Hook 命中，参数 `(side: 0/1, current)`；在游戏写入之后触发
  - `"before_drink"` / `"drink_before"`（v0.28.0，二者同义）：**真正在写入前触发的动态覆盖 hook**。hook cave 在 game thread 执行 `mov [rsi+0x124],eax` 之前跳到 `drink_pre_thunk.asm`，保存寄存器后调 C++ `LuaDrinkPreValue(side, original)`，回调 `fn(side, value)`；`side`: 0=我方/1=对方；第一个回调的 `value` 是游戏原本的 EAX，之后是上一个回调的返回值。**返回数字即覆盖即将写入的值**（自动夹到 0..9999）；返回 nil/不返回/非数字则保持候选值不变。多个回调按注册顺序链式传递，最后一个数字生效。
    回调运行在**游戏线程**（实测 tid 与渲染线程不同），不在 ImGui 帧内：**不能调用 `ui.*`**（会抛 Lua error，可用 `pcall` 捕获），绘图请在 `on_draw` 或 `drink` 里做；`pgst.log`、math/string/table、game/ue/mem/input 等可用。`drink` 仍是写入后通知。
    线程安全：所有 Lua 入口与 hook 共用递归锁 `g_luaApiMutex`；hook 最多 `try_lock_for(25ms)`，超时按原始值写入并记 `DRINK PRE: lua busy -> passthrough`（避免卡死游戏线程）。原有 UI 静态锁（`g_ui[side].lockCurrent`）在 trampoline 之后仍生效，所以静态锁优先级更高。
  - `"cups_ready"`：3 只杯稳定后（g_cupsDisplayReady false→true）
  - `"cups_lost"`：进入洗牌/杯不再稳定（true→false）
  - `"hand_changed"`：当前手牌的 TArray 内容（指针/数量）每帧签名变化时触发 `fn(count)`
  - `"progress_changed"`：每帧对比 level/xp/alcohol_max/initial_hand/hand_limit/lp/coins 七个字段，任意变化触发 `fn()`（v0.24.0）
  - `"mouse_moved"`：游戏窗口前台时鼠标位置每帧变化触发 `fn(x,y)`，坐标是 GetCursorPos 的系统屏幕坐标（v0.24.0；失去前台时重置基准）
  - `"mouse_wheel"`：WndProc 捕获 WM_MOUSEWHEEL，触发 `fn(delta)`；向后滚为负（通常一档 -120），可一次收多个消息（v0.24.0）
  - v0.29.0 对局状态事件（来自 `BCS_MainGameSubsystem`；`game.state()` 可随时取当前值）：`"phase_changed" -> fn(oldPhase, newPhase)`、`"turn_changed" -> fn(oldTurn, newTurn)`、`"game_phase_changed" -> fn(oldInGame:0/1, newInGame:0/1)`、`"first_cheer_changed" -> fn(old,new)`、`"event_scene_changed" -> fn(old,new)`、`"fam_rule_gauge_changed" -> fn(old,new)`、`"round_state_changed" -> fn()`（上面任一字段变化后触发，无参数）
  事件回调异常会记录后移除该回调，不影响其它脚本；事件驱动也计入 Lua 活跃，所以隐藏原版 UI 后仍会继续轮询 timers/events。

**v0.24.0 实测（PID8856）**：`events2_test mouse_moved x=... y=...` 204 条、`mouse_wheel delta=-120` 120 条；`events2_test trigger: coins 999 -> 1000` → `progress_changed level=20 xp=10000545 coins=1000` → `restored coins -> true (original=999)` → `progress_changed ... coins=999`，两次都被事件捕获并恢复原值；`errorLines=0, SEH=0`。第一次 1.2s 触发因 PlayerProgressSubsystem 扫描未完成（game.progress nil）；改成 500ms×30 重试后第一次 attempt=1 就成功。

**v0.25.0 实测（PID8856，ue_get_test.lua，11:10:53）**：`CurrentPlayerLevel auto=20 (number) explicitU32=20`；`CurrentSkillItems type=table n=5`；`UnlockedSkillItems type=table n=3`；`SkillItemRanks(type map) -> string len=80`；`auto FText ItemName -> type=string value=查验`；`ue_get_test done`。类型感知 `ue.get` 可直接读数组，不必 `ue.call`。脚本末尾曾对不存在的 `asset.Name` 做 pcall 测试，所以日志有两行 pcall=false；不影响 `ue_get_test done`。

**v0.26.1 实测（PID18692，ue_ftext_input_test.lua，11:25:10）**：等 2.2 秒让扫描线程找到 KismetTextLibrary CDO 后：`Conv_TextToString(TextProperty input string) ok=true equal=true out=你好 FText! 来自 Lua 的字符串`；`Conv_StringToText(FString) -> retType=string retValue=同一串`；`empty FText input ok=true valueType=string isEmpty=true`；errors=0、SEH=0。FText 输入是调用 Conv_StringToText 构造的临时 FText，引用未手动减引用（少量引用泄漏）；脚本若在注入当帧 CDO 尚未就绪时调用会失败（曾因此 SEH），应先等 `KismetTextLibrary CDO found` 日志/延迟 2 秒。空 FString 原先被误判 nil，v0.26.1 已修为返回 `""`（Num<=1 视为合法空串）。

**v0.27.0 实测（PID18692，drink_before_test.lua，11:37:16–17）**：`DRINK HOOK HIT ... lockP=0 lockO=0` 后 `EVENT drink_before side=1 original=0` → `EVENT drink side=1 current=0`；下一杯 `EVENT drink_before side=0 original=1` → `EVENT drink side=0 current=1`。原始值由新增 cave 槽 `cave+0x328(我方)/0x32C(对方)` 在 `cmpByteZero(lock)` 之前用 `mov [rip+disp32],eax` 保存；未开锁时 original==current。无 error/SEH。

**v0.28.0 实测（PID18692，build_v280，before_drink_override_test.lua，12:03:24–12:04:24）**：回调在 **game thread tid=19796** 执行（`HookedPresent`/`drink` 仍是 render thread tid=12632）。`DRINK PRE: side=0 original=2 -> 7 applied=1 errors=0` → `DRINK PRE HOOK: side=0 original=2 lua=7 written=7 preHits=1` → `drink side=0 current=7`；随后 `original=8→7`、`original=17→7`；对手 `original=5→9`、`original=19→9`、`written=9`、`drink side=1 current=9`。`preHits` 由 cave+0x348 计数从 1 涨到 5。回调内 `pcall(ui.text)` 返回 `ok=false err=... ui.* is not available in before_drink/drink_before callbacks`（守卫生效）。首次 `DRINK HOOK HIT ... preHits=0` 是 v0.27 既有的首次识别分类路径（只记指针不写值），属预期。全程无 Lua error/SEH。脚本把每杯强制成 7/9 仅用于验收；正式使用可按需返回。

**v0.28.1 实测（PID18692，build_v281，drink_override_v281_test.lua，12:10:51–12:14:43）**：`stubLen=187`；删除了首次识别对手分类分支的提前 `jmp site+6`，让首见对手直接落入 `otherPath`。四步边界全部通过：

- 首杯（运行中对手首次被识别）：`V281 A #1 side=1 in=10` → 返回 41 → `DRINK PRE: side=1 original=10 -> 41 applied=1 errors=0` → `DRINK PRE HOOK: side=1 original=10 lua=41 written=41 preHits=1` → `current=41`。**首次对手杯不再绕过 trampoline**。
- 返回 nil：`V281 A #2 side=0 in=12` → `V281 B step=2 side=0 in=12` → `DRINK PRE HOOK: side=0 original=12 lua=12 written=12 preHits=2` → `current=12`（回调执行但未改值）。
- 两回调链式：`V281 A #3 side=1 in=5`（返回 6）→ `V281 B step=3 side=1 in=6`（返回 8）→ `DRINK PRE: side=1 original=5 -> 8 applied=2 errors=0` → `written=8 current=8 preHits=3`（`drink_before` 旧名别名也生效）。
- 回调抛错自动移除：`V281 A #4` 抛 `V281 deliberate callback error`，记 1 条 `LUA: error: before_drink: ...`；同次 `V281 B step=4 side=0 in=5` 仍执行 → `DRINK PRE: side=0 original=5 -> 5 applied=0 errors=1` → `written=5 preHits=4`。之后 12 次命中（12:12:12–12:14:43，preHits 5→16）日志只有 `V281 B step=4 ...`，没有新的 `V281 A #`，没有新的 error，`original==lua==written`，证明确实只移除了出错回调 A、B 继续工作。**注意测试脚本里的 `step` 只在 A 回调里自增，A 被移除后 step 永远停在 4，所以日志不会出现 “step=5”；最后阶段只有 `V281 B step=4` 就是验收脚本的 step5 阶段，不是 hook 卡住**。
- 全程无 SEH、无 lua busy；唯一一条 Lua error 是本次故意触发并被 `lua_pcall` 捕获的。

**v0.29.0 对局状态实测（PID18692，build_v290，round_state_test.lua / round_state_test2.lua，12:30:33–12:47:14）**

- 新发现并在 C++ 扫描中自动定位 `BCS_MainGameSubsystem` 实例（obj `7FF00541B000`；与 PlayerProgressSubsystem 同一 GObjects 扫描，每 300ms）。实测字段：`CurrentPhase` Int@+0xC0、`CurrentTurn` Int@+0x37C、`bIsGamePhase` Bool@+0x58、`bIsFinished1stCheer` Bool@+0x378、`bIsEventScene` Bool@+0x458、`FamRuleGauge` Int@+0x630。`game.state()`（别名 `game.round_state()`）返回 `{phase,turn,in_game,first_cheer_done,event_scene,fam_rule_gauge,subsystem}`。
- 第一局（12:30:33 注入时已在局内）：init `phase=0 turn=0 in_game=1 cheer=0 event=0 gauge=0` → cheer 0→1 → gauge 0→1 → turn 0→1 → **phase 0→1**（12:31:31，drink hook 同一帧）→ gauge 1→2 → turn 1→2 → gauge 2→3 → `in_game 1→0`（12:32:15，gauge→0）。
- 第二局（12:34:46 开新局）：`phase 1→0, turn 2→0, in_game 0→1, cheer 1→0` 全部重置；12:35:09 turn 0→1；12:45:27 gauge 1→2；12:45:33 turn 1→2；12:45:48 gauge 2→3；12:46:20 turn 2→3 且 gauge→0；12:46:36 gauge→1；12:46:39 **phase 0→1**（此时 turn=3，不是每回合都变）；12:46:43 turn 3→4；12:46:59 gauge→2；12:47:14 in_game→0、gauge→0。
- 所有 7 个事件均实测触发；无 Lua error、无 SEH。
- `GetCurrentRoundNumber` 实测在 `phase=1 turn=2 in_game=false` 时返回 **39**；`GetCurrentGameLevelData` 返回 **0**。它不是 `turn`；**未把它纳入 `game.state()` 的 round 字段**，取法：`local ok, round, outs = ue.call(game.state().subsystem, "GetCurrentRoundNumber")`。`CurrentPhase` 不是每回合跳变，只在局内某次推进时 +1（观察到的局都只到 0→1）；`CurrentTurn` 是局内累计回合数（0→4），新局重置为 0。
- **截图对照（v0.29.0，用户 12:49–12:51 第三局 + 8 张 HUD 截图）**：第三局日志 12:49:51 新局 `phase 1→0 turn 4→0 in_game 0→1`；12:50:32 turn 0→1；12:50:49 phase 0→1；12:51:10 gauge 1→2；12:51:32 in_game 1→0。截图右上 HUD 显示「等级 1 轮 40」以及 `TURN 1` / `TURN 2`。与日志对照：`TURN = turn + 1`（turn=0→TURN1、turn=1→TURN2）；「轮」= `GetCurrentRoundNumber + 1`（39→40）；`phase=0` 的截图里显示「等级 1」，即 **HUD 等级 = phase + 1**（phase 0..4 对应 5 个等级/阶段；phase=1 显示等级2 尚未单独截图确认）。因此 `phase_changed` 可理解为**等级/关卡阶段提升**。注：日志面板的 tick 每 2 秒才打印一次，截图里 HUD 可能比日志面板早 0–2 秒。
- 当前测试脚本 `round_state_test2.lua` 每 2 秒打印 `ROUND_STATE2 tick ...` 并在变化时打印 `ROUND_STATE2 change ...`；`round_state_test` 保留为第一版对照。
- 标准 Lua 库全部可用（math/string/table/utf8/coroutine/os/io/debug/package）

### `mem.*`（不加地址白名单，全部原始内存可用）
- `mem.read(addr, type)` — `type`: `u8 i8 u16 i16 u32 i32 u64 i64 f32 f64 bool ptr`；失败返回 nil
- `mem.write(addr, type, value)` → bool
- `mem.read_bytes(addr, len)` → string / nil；`mem.write_bytes(addr, str)` → bool
- `mem.read_cstr(addr[, max])`、`mem.read_wstr(addr[, chars])` → UTF-8 Lua string
- `mem.chain(ptr, off1, ...)`：每一步 `p = *(uintptr_t*)p; p += off`，返回最终地址
- `mem.alloc(size)` → address / nil，`mem.free(addr)` → bool（VirtualAlloc/VirtualFree）
- `mem.scan("48 89 5C 24 ?? ...", limit=16)` → 主模块内 AOB 命中地址表（从 1 开始）
- `mem.base()`（主模块基址）、`mem.self()`（本 DLL 基址）、`mem.pid()`

**v0.31.0 数值内存扫描（CE 风格：首扫 → 二扫/多扫）：**
- `mem.first_scan(type, value[, opts]) → count`（别名 `mem.scan_value`）：对**所有已提交可写页**扫描值。`type`: `i8/i16/i32/i64/u8/u16/u32/u64/f32/f64`（`int/dword/float/double/ptr` 等别名）。`opts = {min=, max=, align=, limit=, writable_only=, all=}`：默认 `align=type大小`、`limit=500000`、`writable_only=true`；`{all=true}` 改为扫所有可读页（慢很多）。`limit` 达到时 `mem.scan_truncated()` 为 true。实测全可写扫描 3109 个 region、3.16s；指定 min/max 小范围 f32 为 0ms。
- `mem.next_scan(op[, value[, value2]]) → count`（别名 `mem.scan_next`）：对上次剩余候选逐个读当前值筛选并更新快照。`op`: `exact`（当前值等于 value）、`changed`/`unchanged`（与上次比，无需 value）、`increased`/`decreased`（与上次比，无需 value）、`bigger`/`smaller`（相对 value）、`range`（value ≤ 当前 ≤ value2）。可反复调用多扫。
- `mem.scan_results([offset=0[, limit=100]]) → {{address=, value=}, ...}`、`mem.scan_count()`、`mem.scan_reset()`、`mem.scan_truncated()`。
- 实测 build_v311 / PID 17704（`mem_scan_test.lua`）：`first i32 111222333` 得 17 个（`own addr found=true`），写回 marker+1 → `changed` 10 个 → `exact marker+1` 3 个 → 改 marker+100 后 `increased` 3 个 → 改 marker+50 后 `decreased` 3 个 → `range 40..60` 3 个；`f32 123.5` 指定范围得 1 个且值正确。首扫日志 `time_ms=3157 writable_only=1 truncated=0 regions=3109`。无 Lua error/SEH。
- 限制：只支持按值首扫（**暂不支持 unknown initial value**），无指针扫描/反汇编/“谁改写”；首扫是同步的，大范围首扫会短暂占住渲染/Lua 线程（可写页全扫约 3s）。

### `game.*`（高层游戏 API）
- 酒量：`game.you()` / `game.femme()` / `game.side("you"|"femme"|0|1)`
  - 返回 `{current,previous,max,busted,is_busted,pct,address}` 或 nil（未扫描到）
  - `game.set_current(side, value)`、`game.set_max(side, value)` → bool
  - `game.lock_current(side, value)` / `game.lock_current(side, nil)` 解锁；`game.lock_max(...)` 同上，持续强制
- 成长：`game.progress()` → 表：`level, xp, alcohol_max, initial_hand, hand_limit, lp, coins`
  - `game.set_progress(key, value)` → bool（不持续锁定；持续锁定用原版 UI 勾选）
- 杯子：`game.glasses()` → 数组（1-based），元素
  `{slot,alcohol,final_alcohol,result_alcohol,glass,drink_data,opened,known,focused}`
  - `game.set_cup(slot1to3, degree)` → bool；`game.reveal(bool)` 设置“强制已查验”开关
- 手牌：`game.hand()` → 数组，元素 `{slot,id,name,asset}`
  - `game.hand_add(id)`、`game.hand_remove(slot1based)`、`game.hand_replace(slot1based,id)`
  - `game.hand_clear()` → 移除张数；`game.hand_set({id1,id2,...})` → 实际添加数
- 酒诡：`game.skills()` → 18 项数组，元素
  `{id,name,unlocked,rank,state}`；`state`: 0未解锁 / 1 Lv.1 / 2 Lv.2 / 3 Lv.3 / 4 Lv.MAX；`rank` 是0基 raw rank
  - `game.set_skill_state(id, state)` → bool
  - `game.set_all_skills_max()` — 全解锁并 Lv.MAX
- `game.refresh()` — Notify + SyncHandCards 刷新游戏 UI
- 对局状态（v0.29.0）：`game.state()` / `game.round_state()` → 表 `{phase, turn, in_game, first_cheer_done, event_scene, fam_rule_gauge, subsystem}`，未发现子系统时返回 nil；`subsystem` 是对象地址可配合 `ue.call(sub, "GetCurrentRoundNumber")` 等高级调用。变化事件见 `pgst.on_event` 的 v0.29.0 列表。

### `ui.*`（真正的 ImGui，同一 ImGui Context，独立窗口）
- `ui.window(id, title, callback, opts?)`
  - `opts = {x=, y=, w=, h=, no_titlebar=, no_resize=, no_move=, no_collapse=, auto_resize=, no_background=, no_inputs=, menu_bar=}`
  - 窗口显示在游戏上方；可以拖动（默认有标题栏）。ID 由 `title###pgst_lua_<id>` 稳定生成
- `ui.text(s)`、`ui.colored_text(r,g,b,a,s)`
- `ui.button(label[, width]) → clicked`
- `ui.checkbox(label, bool) → bool`
- `ui.input_int(label, value[, step]) → newvalue`、`ui.input_float(label,value) → newvalue`
- `ui.slider_int(label,value,min,max) → newvalue`、`ui.slider_float(label,value,min,max) → newvalue`
- `ui.input_text(label, value) → string`
- `ui.combo(label, index0, {"a","b",...}) → index0`
- `ui.progress(fraction[, overlay_text])`
- `ui.separator()`、`ui.spacing()`、`ui.new_line()`、`ui.same_line()`、`ui.tooltip(text)`
- `ui.set_main_visible(bool)` / `ui.get_main_visible()`
- `ui.window_rect()` → x,y,w,h（当前 ImGui 窗口屏幕坐标/尺寸；可在 window callback 内做绝对坐标绘制）
- `ui.text_size(s[, font_size])` → w,h
- `ui.cursor_screen_pos()` → x,y（当前布局光标屏幕坐标，用于 DrawList 和普通控件混排）
- `ui.set_cursor_screen_pos(x,y)` / `ui.dummy(w[,h])` / `ui.available_size()` → w,h
- `ui.load_font(path[, size[, cjk]])` → font handle（lightuserdata）或 nil（v0.17.0）。运行中动态加载 TTF/TTC（如 `C:\Windows\Fonts\msyhbd.ttc`），默认 `size=18`、`cjk=true` 使用 ImGui 中文全字符范围；相同 path+size+mode 会返回缓存句柄。**脚本加载时调用一次，不要在 on_draw 每帧加载。**
- `ui.with_font(font, size_or_0, fn)` — 在回调内 PushFont/执行/自动 PopFont；`size=0` 保持当前字号。保证异常也会 Pop，避免字体栈污染。例：`ui.with_font(bold, 26, function() ui.text("微软雅黑 Bold 26") end)`。
- `ui.current_font()` → 当前 ImFont* 句柄；`ui.set_default_font(font_or_nil)` → 设置/恢复全局默认字体（影响后续窗口；谨慎调用）。

**v0.30.0 UI 控件包（v0.30.1 修复 Tab ID 稳定性）：**
- `ui.input_text_multiline(label, value[, w=-1[, h=80]]) → string`（8192 字节缓冲）
- `ui.tab_bar(id, fn)` + `ui.tab_item(label, fn)`：**id/label 直接作为 ImGui 稳定 ID**（不要给 tab 套自增 ID；选中 Tab 的回调会绘制数量不定的控件，自增 ID 会漂移导致点不动 Tab）。同一 tab_bar 内 label 要唯一（可用 `"标题###稳定id"`）。
- `ui.table(id, columns, fn[, opts])`：`columns` 可以是列数（回调里自己 `ui.table_setup_column(label, width)`）或字符串数组（自动 setup 每列）。回调内：`ui.table_headers_row()`、`ui.table_next_row()`、`ui.table_next_column() → bool`、`ui.table_set_column(i) → bool`、`ui.table_column_count()`。opts：`borders, resizable, row_bg`（默认都 true）、`scroll_x, scroll_y, hideable, sortable, sizing_fixed_fit, sizing_stretch, flags`。width>0 固定宽，<0 Stretch（权重=abs(width)）。
- `ui.menu_bar(fn)`（需要 `ui.window(..., {menu_bar=true})`）、`ui.main_menu_bar(fn)`、`ui.menu(label, fn[, enabled])`、`ui.menu_item(label[, selected[, enabled]]) → clicked`
- `ui.open_popup(id[, flags])`、`ui.is_popup_open(id[, flags])`、`ui.popup(id, fn[, windowFlags]) → bool`、`ui.close_current_popup()`
- `ui.open_modal(title)`、`ui.modal(title, fn) → bool`、`ui.close_modal(title)`（内部维护 modal open 表；`open_modal` 后同帧调用 `modal`，都在同一 window ID 栈下）
- `ui.listbox(label, index0, itemsTable[, heightItems=-1]) → index0`（0-based）
- `ui.plot_lines(label, values, opts?)` / `ui.plot_histogram(...)`；opts：`{w,h,scale_min,scale_max,overlay,color={r,g,b,a}}`
- `ui.style_var(name, value)` 扩展：向量样式可 `ui.style_var("ItemSpacing",{x=6,y=6})` 或 `ui.style_var("FramePadding",6,4)`；支持 `WindowPadding/WindowMinSize/WindowTitleAlign/FramePadding/ItemSpacing/ItemInnerSpacing/CellPadding/TouchExtraPadding/TableAngledHeadersTextAlign/ButtonTextAlign/SelectableTextAlign/SeparatorTextAlign/SeparatorTextPadding/DisplayWindowPadding/DisplaySafeAreaPadding/SymbolArrowSizeFactor`，以及大量标量（Alpha/DisabledAlpha/WindowBorderHoverPadding/ScrollbarPadding/Tab/MinWidth/CloseButtonMinWidth/TabBarOverlineSize/TableAngledHeadersAngle/TreeLines*/MenuItemRounding/SelectableRounding/DragDropTarget*/ColorMarkerSize/InputTextCursorSize/Separator*/SymbolArrow*/Tessellation…）。
- `ui.load_font(path, size[, cjk[, extraChars]])`：第4个字符串参数把这些字符加入自定义 Glyph 集合（和 `cjk` 选项叠加），例如 `ui.load_font("C:\\Windows\\Fonts\\msyh.ttc", 18, false, "自定义字形ABC")`。

**v0.30.0 图片新增：**
- `ui.load_gif(path) → id`：GDI+ 解码全部 GIF 帧（每帧 SRV + delay，按 GetTickCount64 循环）；`ui.image/gif` 直接用 `LuaTextureCurrentSrv` 的当前帧，所以普通 `ui.image` / `ui.image_button` / `ui.draw_image` 自动动画。`ui.gif_frame_count(id)` 返回帧数（静态图返回 0）。
- `ui.create_texture(width, height, rgbaBytes) → id`：从内存的 RGBA 字节直接建 IMMUTABLE 纹理（960×540 上限 16M 像素）。
- `ui.draw_image_uv(id, x,y,w,h, u0,v0,u1,v1[, r,g,b,a[, rounding]])`：UV 裁剪；UV 是 0..1（可超出/重复）。
- `ui.draw_image_sliced(id, x,y,w,h, left,right,top,bottom[, r,g,b,a])`：九宫格，border 单位=源图像素（自动限制到图像/目标大小）。
- GIF 动画实测（v0.30.0）：`ui_test.gif 64x64 frames=4 id=2` 加载成功（未逐帧截图验收）。

**v0.30.0–v0.30.2 音视频初版（历史：RGB32 路径；v0.30.3 已换成 NV12，见下）**
- `ui.load_video(path[, maxDim=960]) → id`：Media Foundation 解码 H.264 等；`maxDim` 请求输出等比缩小（但本次 1918→960 被 SourceReader 拒绝，会自动回退原尺寸 native，并写 `MEDIA: scaled RGB32 type rejected ... retrying native size`）。音频整段解码为 PCM 缓存（内存），`ui.video_play` 时用 waveOut 播放。失败返回 nil。
- `ui.video_play(id) → bool`（从头开始；`SetCurrentPosition(0)` + 解码首帧 + waveOut 播放音频）；`ui.video_stop(id)`；`ui.video_set_loop(id,bool)`（默认 true）；`ui.video_is_playing(id)`；`ui.video_duration(id)`（秒）；`ui.video_size(id) → w,h`。
- **v0.30.4 新增**：`ui.video_pause(id) → bool`（暂停视频 tick + `waveOutPause`，保留位置）；`ui.video_resume(id) → bool`（把暂停期间的墙钟时长补进 nextDueMs + `waveOutRestart`）；`ui.video_is_paused(id)`；`ui.video_time(id)` → 当前已解码帧时间戳（秒，暂停时冻结）。实测 PID17704 build_v307（`sample-10s-360p.webm`）：`VCTRL pause=true time=1.268` → 1.2s 后 `time=1.268 delta=0.000` → `resume=true` → 1.2s 后 `time=1.869 delta_from_pause=0.601`（游戏后台低帧率下视频 tick 变慢，但恢复推进）。对应输入新增：`input.mouse_move_relative(dx,dy)`（SendInput MOUSEEVENTF_MOVE 相对移动；仅游戏窗口前台时发送，返回 bool；别名 `mouse_move_rel`）。UI 测试窗口有「相对鼠标 +20,+10」按钮（未自动点击）。
- `ui.video_image(id[,w[,h]])`：普通 ImGui::Image 布局；`ui.video(id,x,y,w,h[,r,g,b,a])`：DrawList 绝对坐标绘制；`h` 省略按原比例。渲染的是当前 `srv`，播放进度由每帧 `LuaPollVideos`（在 LuaPollEvents 里）按 frameMs 解码推进；循环到末尾会自动 seek 0 并重启音频。
- **v0.30.0 踩坑/修复**：① `MFVideoFormat_RGB32` 的 X 字节（alpha）通常为 0，直接当 B8G8R8A8 给 ImGui 会全透明（只闻其声不见其图）→ 拷贝时 `px |= 0xFF000000`；② 解码缓冲按宏块对齐，实测 `测试.mp4` 1918×1078 的 buffer len=8,355,840 = 1920×1088×4（真实 pitch 7680），而 `MF_MT_DEFAULT_STRIDE` 只报 7672 → 逐行错位 8 字节导致画面斜着。优先 `IMF2DBuffer::Lock2D` 取 pitch；拿不到时从 buffer length 回推（找 `len%pitch==0 && rows∈[height,height+64]` 的最小平坦 pitch），实测推到 7680。`视频 reader 640x360 stride=2560`（低清专用样本）→ `first frame pitch=2560 len=942080`（实际补到 368 行，取前 360 行）画面应正常。
- **音频生命周期**：每个 LuaVideo 记录 `owner = lua_State*`（加载它的脚本 state）。`LuaStopScript` / `LuaShutdownRuntime` 调用 `LuaReleaseMediaForState`：`waveOutReset`+`waveOutUnprepareHeader`+`waveOutClose`、释放 reader/texture，并把视频标 closed；停止/重载脚本后不会继续播放（v0.30.1 修复：之前只在整块卸载时释放）。另 v0.30.2：游戏窗口最小化时 `LuaPollVideos` 停止所有视频并停音频，直到用户重开/恢复播放。
- 实测加载（PID 8504，build_v304）：`视频 reader 1918x1078 stride=7672 frameMs=33.333 duration=141.10s`；`audio PCM channels=2 rate=48000 bits=16 bytes=27082752 dur=141.06s`；低清 `sample-10s-360p.mp4` 640×360 29.97fps 10.22s，`first frame pitch=2560 locked2d=0 len=942080`，自动播放 `autoplay ok=true play=true`。H.264 1080p 在 Present thread 软解+8MB 拷贝会导致卡顿（用户反馈），故默认用低清样本；`maxDim` 缩放未能被 SourceReader 接受，后续可改成自建 IMFVideoProcessor 或丢帧/限帧。
- 注意：`.webm` 未测试（Windows MF 需系统 VP8/VP9 解码扩展）；本次只用 `sample-10s-360p.mp4`。

**v0.30.3 音视频性能修复（NV12 直出 + 自写 YUV→BGRA + 2x CPU 缩小）**

- 独立 benchmark（`notes/mfbench/mfbench.exe`，120 帧取平均，1080p `测试.mp4`）：请求 `RGB32` 时 SourceReader 的软件色彩转换是瓶颈：avg `ReadSample` **31.70ms/帧**（最高 94ms，仅 31.5fps 上限）；请求 **`NV12`** 时 avg `ReadSample` **2.08ms/帧** + `ConvertToContiguousBuffer/Lock` **~1.7ms/帧** → >400fps 解码能力。H.264 解码本身不是瓶颈。
- `ui.load_video(path[,maxDim=960])` 现在直接请求 `MFVideoFormat_NV12`，由 C++ 做 BT.601 limited-range NV12→BGRA（`298/409/100/208/516` 整数系数，A=0xFF）。`maxDim>0` 时转换阶段按 **2 的幂次降采样**（1080p 源 1918×1078 → texture **959×539**，只转换约 1/4 像素）；`maxDim=0` 保持源尺寸。不再使用 SourceReader 的 RGB32 色彩转换/缩放。
- NV12 缓冲同样宏块对齐：实测 1080p `video reader 1918x1078 NV12 reportedStride=1918 frameMs=33.333`，`first frame NV12 pitch=1920 rows=1088 len=3133440`（=1920×1088×1.5）；低清 `640x360 NV12 reportedStride=640`、`first frame NV12 pitch=640 rows=368 len=353280`。pitch/rows 现在由 buffer len 反推（`len*2/(cand*3)` 整数且 rows∈[height,height+64] 的最小 cand），解析 Y 平面 + 交错 UV 平面。
- 实测（PID 17704，build_v306）：`MEDIA: video reader 640x360 NV12 reportedStride=640 frameMs=33.367 duration=10.22s`；`audio PCM channels=2 rate=44100 bits=16 bytes=1806336 dur=10.24s`；`first frame NV12 pitch=640 rows=368 len=353280`；autoplay true。只读截图确认 360p 画面正常（`notes/v0.30.3_lowres_playback.png`）。切 1080p：`MEDIA: video reader 1918x1078 NV12 reportedStride=1918 frameMs=33.333 duration=141.10s` → `MEDIA: CPU colour-convert downscale x2 -> texture 959x539 (source 1918x1078)` → `first frame NV12 pitch=1920 rows=1088 len=3133440` → 用户实测“播放很牛逼”（流畅）。
- 停止/重载脚本清理的日志实证：`MEDIA: release video id=1 (lua state stopped)`、`id=2` 于重载前出现；重载后重新加载 id=3/4。v0.30.2 的 `MEDIA: stop video id=... (game window minimized)` 在最小化时触发（需 Present 仍调用 LuaPollVideos）。
- 仍有小限制：1080p→959×539 是最近邻抽样（质量一般但快），无硬件 DXVA；音视频都在 render thread 上（现在负载已低）；`.webm` 未测。

### `ui.*` 原生独立音频（v0.31.7 / v0.31.8）
- `ui.load_audio(path) → id / nil`：直接加载纯音频（例如 `.mp3`），不需要视频轨。用 Media Foundation 的音频 SourceReader 解码为 PCM 并整段缓存在内存；文件不存在或解码失败返回 `nil`，原因写日志。
- 控制函数：`ui.audio_play(id[, startSeconds])`（默认从头；**v0.31.8** 可传起始秒）、`ui.audio_stop(id)`、`ui.audio_set_loop(id, bool)`（默认 `true`；播完自动从头再播）、`ui.audio_is_playing(id)`、`ui.audio_duration(id)`（秒）、`ui.audio_pause(id)`、`ui.audio_resume(id)`、`ui.audio_is_paused(id)`。
- **v0.31.8 seek**：`ui.audio_play(id, 5.5)` 从 5.5 秒直接开始；`ui.audio_seek(id, seconds)` 在**播放中或暂停中**跳到指定秒数并继续原来的播放/暂停状态（未在播放时返回 false；要重新开始请用 `audio_play(id, 秒)`）。负数按 0 秒，等于/超过时长的位置按 0 秒处理；偏移按 PCM block 对齐。`audio_play` 的起始秒只作用于本次；播完循环时从头开始。
- audio id 与 video id 共用同一个媒体表。`audio_*` 是同一底层函数的别名，所以 `ui.video_play/stop/set_loop/is_playing/is_paused/duration` 也接受 audio id；不要对纯 audio id 调用 `ui.video_image` / `ui.video`（没有纹理，不显示）。`video_time` / `video_size` 对纯音频没有意义。
- 生命周期与视频相同：音视频都挂在加载它的 Lua state 上，脚本停止/重载会停止并释放；游戏窗口最小化时 C++ 会停止所有媒体。恢复窗口后，若要继续播放需要 Lua 再次 `ui.audio_play(id)`。
- 音频整段 PCM 缓存在内存（与 `ui.load_video` 的音频轨同一机制）；同一路径重复 `ui.load_audio` 返回同一个 id。

**v0.17.0 字体验收**：`font_test.lua` 加载 `C:\Windows\Fonts\msyhbd.ttc` size20；日志 `loaded font ... font=...`、`bold_load=true`。只读截图确认：默认字体正常；`ui.with_font(bold,26)` 的中文/英文粗体 26px 明显可见；`with_font(bold,0)` 正常；回调结束后下面恢复默认字体，无崩溃、`Lua error=0`。

### `ui.*` 图片 / 纹理（v0.18.0）
- `ui.load_image(path)` → **整数 image id** / nil。Windows WIC 解码 PNG/JPG/BMP/GIF 等为 32bpp RGBA → `ID3D11Texture2D`（IMMUTABLE）→ `ID3D11ShaderResourceView`；同路径字符串缓存（重复返回同一 id）。文件不存在/解码失败返回 nil 并写日志。**在脚本加载时调用一次，不要在 on_draw 每帧加载。** 用 `pgst.scripts_dir()` 拼脚本目录里的相对资源路径（如 `assets\test_banner.png`）。
- `ui.image(id[, w[, h]])` — 普通 ImGui 布局图片项；不传尺寸用原始宽高，只传 w 按比例算 h。
- `ui.image_button(id, w, h[, str_id])` → clicked(bool)。**v0.19.0 修复**：默认按 Lua 调用点（source:line）生成跨帧稳定 ID，点击才可被 ImGui 识别；同一行多个图片按钮需传第4个唯一 `str_id`。可放 `ui.with_font` 内。
- `ui.draw_image(id, x,y,w,h[, r,g,b,a[, rounding]])` — 当前窗口 DrawList 绝对屏幕坐标绘制；颜色/alpha tint 默认白色不透明；rounding>0 用 AddImageRounded 圆角裁剪。可与 `ui.dummy(w,h)` 配合占位。
- `ui.image_size(id)` → 原始 width,height。
- 纹理缓存全局保留到 DLL 卸载（重新扫描脚本不会重复解码）；`ShutdownImGuiForUnload` 在释放设备前先释放全部 SRV。
- **v0.18.0 验收**（PID22232）：日志 `loaded image ... test_banner.png 480x200 id=1`、`image_test load=true id=1`、`missing_is_nil=true`、`cache_same_id=true`、`size=480x200 version=0.18.0-lua`、`execute -> OK`、`errorLines=0`。只读截图确认：WIC PNG 纹理可见；`ui.draw_image` 圆角缩放；`ui.image` 原始480×200；tinted draw_image 颜色/alpha 生效；image_button 外观正常（点击日志尚未触发）。
- 测试资源：`C:\Users\Public\PGSTMod\assets\test_banner.png`（480×200 RGBA PNG，生成源同仓库 `scripts/assets/test_banner.png`）。

### 主面板 UI 自适应宽度（v0.19.0）
- 主面板 `AlwaysAutoResize` 的宽度不再固定限制在430..620；约束为最小360、最大 `DisplaySize.x-36`，按当前标签页内容自然宽度增/缩。
- 顶部 `Insert 隐藏` 不再用 `SameLine(GetWindowWidth()-...)` 靠旧宽度定位（那会把旧宽度写回 `ContentSizeIdeal`，让窗口只能变宽不能缩回）；现在接在版本/Hook状态同一行自然排版。
- `MainTextWrapped` 使用固定最大换行宽度（`clamp(DisplaySize.x-100,280,620)`），让文本的自然长度可以撑开窗口，切换标签时可缩回。
- 日志 `MAINUI: activeTab=N width=...` 在宽度/标签变化时记录。v0.19.0 实测：酒量(F0) 437px、脚本(F4) 510px（再触发布局为511）、杂项(F5) 497px、成长(F3) 缩回360px；证明可增可缩，`errorLines=0`。

### 更多控件 / 查询（v0.20.0）

- `ui.selectable(label, selected?) → clicked`
- `ui.radio_button(label, active_bool) → clicked`（用表的索引维护当前选中项）
- `ui.tree(label, fn[, default_open])` — 打开时执行 `fn`；内部 TreeNodeEx/TreePop 自动成对，回调异常也会 TreePop
- `ui.collapsing_header(label, fn[, default_open])` — 展开时执行 `fn`
- `ui.child(id, w, h, fn[, border])` — 回调式 BeginChild/EndChild（异常也会 EndChild）
- `ui.push_id(id_or_number, fn)` — PushID → pcall(fn) → PopID；同标签控件用不同 ID 区分
- `ui.disabled(disabled_bool, fn)` — BeginDisabled/EndDisabled 自动成对
- `ui.drag_int(label, value, speed[, min, max]) → newvalue`
- `ui.drag_float(label, value, speed[, min, max]) → newvalue`
- `ui.color_edit(label, r,g,b,a) → r,g,b,a, changed`（ImGui ColorEdit4，带 alpha 条）
- `ui.same_line([offset[,spacing]])` — v0.20 起可指定偏移/间距
- 上一控件查询：`ui.is_item_hovered() → bool`、`ui.is_item_active() → bool`、`ui.is_item_clicked([mouseButton=0]) → bool`
  - 注意：`ui.button()` 的返回是**松开时** clicked；`ui.is_item_clicked()` 是**按下时**为 true。同一物理点击两个判断都写会各执行一次（这是 ImGui 语义，不是重复事件 bug）。
- 新增 DrawList 图元（绝对屏幕坐标，作用于当前窗口 DrawList）：
  - `ui.draw_triangle_filled(x1,y1,x2,y2,x3,y3, r,g,b,a)`
  - `ui.draw_triangle(x1,y1,x2,y2,x3,y3, r,g,b,a[, thickness])`
  - `ui.draw_polyline({{x1,y1},{x2,y2},...}, r,g,b,a[, thickness[, closed]])`
  - `ui.with_clip_rect(x1,y1,x2,y2, fn[, intersectBool=true])` — 回调内绘制受裁剪；自动 PopClipRect。这是 DrawList 层裁剪，不裁剪后续普通 ImGui 控件。
- v0.20.0 验收（PID22232）：`widgets_test.lua` 加载成功/显示正常；09:52-10:01 日志验证 radio=1/2/3、color 连续多次调节、child_checkbox true/false、child_button clicked、push_id groupA/groupB/999 三个同名按钮、probe 的 press/release 各一条、disabled=true/false 状态切换。`drag_int`/`drag_float` 均已实测可拖动（合计227条日志，数字框样式无滑轨）；随后把测试脚本 Int 改为 `ui.slider_int`，出现带滑块轨道并记录99条 `widgets_test slider_int=...`（10:01:57，到100），Float 保留 drag_float；`errorLines=0`。用户确认测试完全成功后已卸载。

### `ui.*` DrawList（v0.12.0，全屏绝对坐标；用 `ui.window_rect()` 取当前窗口位置）
- `ui.draw_line(x1,y1,x2,y2, r,g,b,a[, thickness])`
- `ui.draw_rect(x1,y1,x2,y2, r,g,b,a[, thickness[, rounding]])`
- `ui.draw_rect_filled(x1,y1,x2,y2, r,g,b,a[, rounding])`
- `ui.draw_rect_gradient(x1,y1,x2,y2, topR,topG,topB,topA, bottomR,bottomG,bottomB,bottomA)` — 上下渐变
- `ui.draw_circle(cx,cy,radius, r,g,b,a[, thickness[, segments]])`
- `ui.draw_circle_filled(cx,cy,radius, r,g,b,a[, segments])`
- `ui.draw_triangle_filled / ui.draw_triangle / ui.draw_polyline / ui.with_clip_rect`（v0.20.0）
- `ui.draw_text(x,y, r,g,b,a, text[, font_size])` — `font_size=0` 用默认字体大小
- `ui.style_color(nameOrIndex, r,g,b,a)` — 改全局 ImGui Style 颜色（会同时影响原版面板）；支持 `WindowBg/ChildBg/PopupBg/Border/FrameBg/FrameBgHovered/FrameBgActive/TitleBg/TitleBgActive/ScrollbarGrab/CheckMark/SliderGrab/SliderGrabActive/Button/ButtonHovered/ButtonActive/Header/HeaderHovered/HeaderActive/Separator/Tab/TabHovered/TabSelected/TabDimmed/TabDimmedSelected/TableHeaderBg/TableRowBg/TableRowBgAlt/TextSelectedBg/PlotLines/PlotHistogram/ModalWindowDimBg/NavCursor` 等，或直接传 ImGuiCol 数字索引。
- `ui.style_var(name, value)` — 目前支持标量：`WindowRounding / ChildRounding / FrameRounding / PopupRounding / ScrollbarRounding / GrabRounding / TabRounding / WindowBorderSize / FrameBorderSize / ScrollbarSize / GrabMinSize`

DrawList 示例（完整见 `C:\Users\Public\PGSTMod\draw_demo.lua`）：
```lua
ui.window("demo","My Menu",function()
  local x,y,w,h = ui.window_rect()
  ui.draw_rect_gradient(x+8,y+40,x+w-8,y+96, 0.25,0.55,1,1, 0.1,0.25,0.55,1)
  ui.draw_rect(x+8,y+40,x+w-8,y+96, 0.6,0.85,1,1, 2, 8)
  ui.draw_text(x+18,y+49, 1,1,1,1, "Hello DrawList!", 20)
  ui.draw_circle(x+28,y+132, 8, 1,0.7,0.3,1, 2)
end,{x=500,y=120,w=420,h=230})
```
Timer 示例：
```lua
local id = pgst.every(500, function() pgst.log("tick") end)
pgst.after(800, function() pgst.log("delayed"); pgst.cancel(id) end)
```
定时器随脚本 state：停止/重载脚本会自动移除其所有 timer 和 on_draw 回调。回调异常只报错一次并移除该 timer，不杀游戏。
实机日志（v0.12.0）：`draw_demo.lua loaded` → 500ms tick1 → 800ms after fired → tick2 → tick3 → `timer canceled=true`；随后 `draw_demo button clicked, ticks=3`（用户点了窗口按钮），日志 `errorLines=0`。

**v0.16.0 修正示例**：先 `ui.cursor_screen_pos()` 取 `x,y`、`ui.available_size()` 取 `w,h`，先画渐变/边框/文字，`ui.dummy(w,70)` 占位，之后再调用 `ui.text` / `ui.button`。这样普通控件会从 DrawList 卡片下面继续排，不再重叠。只读截图已确认排版正确。

**v0.16.0 模块验收**：`modules_test.lua` 成功 `require("inspect")=true require("dkjson")=true`，`inspect({...})` 输出表内容、`dkjson.encode` 输出 JSON；`draw_demo` 定时器仍正常。`hand_changed` 也已实测：00:07:04 重扫 → `hand before=5 ids=2,1,1,1,1` → `hand_set same -> 5` → `EVENT hand_changed count=5`；随后游戏内手牌变化依次触发 count=6/3/2/1/2，`errorLines=0`。

## `input.*`（v0.21.0：键盘/鼠标发送 + 鼠标监听）

**默认安全阀**：发送类输入只允许在 `GetForegroundWindow() == g_gameHwnd`（游戏窗口前台）时生效；否则 `*_down/key_tap/click/move/wheel` 返回 false。`key_up/mouse_up` 始终允许发送，保证能释放。Lua 的 `os.execute` 等标准库仍然存在，但下面的 API 是正式、可控的接口。

### 键盘
- `input.is_foreground()` → bool（当前游戏窗口是否前台）
- `input.is_key_down(vk)` → bool（GetAsyncKeyState 轮询，不要求回调注册）
- `input.key_down(vk)` → bool：SendInput 按下（`vk` 1..255；仅游戏前台）
- `input.key_up(vk)` → bool：SendInput 松开（不要求前台，释放用）
- `input.key_tap(vk[, hold_ms=60])` → bool：按下并在 `hold_ms` 后由渲染线程自动松开（pending release 队列，即使 Lua 暂停回调也会释放）
- `input.on_key(vk, fn)` — 同 `pgst.on_key`，只在游戏窗口前台、按键上升沿（每帧轮询）触发 `fn(vk)`。

### 鼠标（button：1=左 2=右 3=中 4=侧键1(XBUTTON1) 5=侧键2(XBUTTON2)）
- `input.mouse_pos()` → x, y（系统屏幕坐标）
- `input.mouse_move(x, y)` → bool：SetCursorPos 绝对移动（仅游戏前台）
- `input.mouse_down([button=1])` / `input.mouse_up([button=1])` → bool
- `input.mouse_click([button=1[, hold_ms=60]])` → bool：按下 + 延时自动松开（与 `key_tap` 同一 pending release 队列）
- `input.mouse_wheel(notches)` → bool（正=向上滚，负=向下）
- `input.is_mouse_down([button=1])` → bool
- `input.on_mouse(button, fn)` — 监听鼠标按键上升沿，回调 `fn(vk)`；映射 vk: 左1=1 右2=2 中3=4 侧键1=5 侧键2=6；同样需要游戏窗口前台

### 能力边界
- 键盘 **不是“全部键都验证”**：接口接受1..255虚拟键码，字母/数字/F1~F24/方向/修饰键等常见键可用；常见 extended keys 会带 `KEYEVENTF_EXTENDEDKEY`。**未逐一实测所有键**；已验证 F9/F10 发送、F9/F10 监听、F5/F6/F8 物理键监听成功。极短的点击少于一个渲染帧(约16ms)可能被 GetAsyncKeyState 轮询漏掉；长按只触发一次上升沿（没有按键重复回调）。没有游戏手柄、触摸、IME 文本或全局原始输入/后台热键支持；`on_key/on_mouse` 仅游戏前台。
- 鼠标：控制通过 Win32 SetCursorPos + SendInput(MOUSEEVENTF_*)（绝对屏幕坐标，不是 FPS 原始相对移动）；已验证左键 click(80ms) 真正点中 ImGui 按钮、mouse_move ±40/20 并恢复、左右键监听。中键/侧键/滚轮已包装但未单独实测。没有鼠标移动回调或滚轮监听事件（可在 on_draw 用 `input.mouse_pos()` 自行轮询）。
- 不能绕过管理员权限/UIPI：若游戏以更高完整性运行而 DLL 未提升，发送可能被系统丢弃并返回 false；Win 键、Ctrl+Alt+Del 等系统保留操作不可靠/不允许。

### v0.21.0 验收（PID22232，用户点 F6/F7/F8 后读日志）
```
input_test F6: input.key_down(F9) -> true
input_test LISTEN F9 from synthetic key_down/key_up
input_test input.key_up(F9) -> true pos=1101,410
input_test F7: before mouse=1117,443
input_test input.mouse_move(x+40,y+20) -> true
input_test mouse_move restored -> true pos=1117,443
input_test F8: input.key_tap(F10,100) -> true
input_test LISTEN F10 from key_tap
input_test F5: input.mouse_click(1,80) -> true
input_test BUTTON remained: input.mouse_click clicked this button   (7次)
input_test LISTEN on_mouse left vk=1   (58次)
input_test LISTEN on_mouse right vk=2  (9次)
```
重载后 errorLines=0。首次 10:07:16 曾因测试脚本误写 `pgst.on_mouse` 报错，已改成 `input.on_mouse`。

## `ue.*`（v0.14.0，通用 UE5 反射）

GObjects / FProperty / UFunction 都不需要预先硬编码类名，直接扫当前进程的 UE 反射数据。

- `ue.name(obj)` → `UObject::GetName`（可能含全路径）；`ue.class_name(obj)` → 直接 UClass 名；`ue.class(obj)` → UClass 地址
- `ue.fname(text)` → `componentIndex, number` 或 nil（v0.23.0+）：遍历 FNamePool 把字符串解析成 FName 两字段；支持尾部 `_N` 数字后缀（仅当完整文本本身不在 pool 时）。一次构建缓存（当前游戏约10万条，约200ms）；找不到返回 nil。
- `ue.find(namePattern[, classPattern[, limit]])` → 地址数组（1-based）。**不区分大小写子串匹配**；`namePattern=nil` 表示不过滤名字。例：`ue.find("PlayerProgressSubsystem", nil, 16)` 会同时匹配 Class/Function/CDO/实例，通常要再筛 `ue.class_name(obj) == "BCS_PlayerProgressSubsystem"`（实例）。limit 默认32，最大512。
- `ue.props(obj)` → 数组，每项 `{name, type, offset, size, array_dim, flags, class, address}`。`type` 为 FFieldClass 类型名（IntProperty/ArrayProperty/MapProperty/StructProperty/TextProperty...，v0.23.0+）。会沿 Super 链列出所有属性（57 个 BCS_PlayerProgressSubsystem）。
- `ue.get(obj, propName[, type])` → 读属性值（**v0.25.0 类型感知**）。type 省略时按 FFieldClass 类型分派：Int→number、Float/Double→number、Bool→bool、Object→address、ArrayProperty→Lua 表（含元素类型转换，TextProperty 元素会尝试 FText 解码，Struct 元素 raw bytes）、NameProperty→字符串、Str→FString、TextProperty→FText 字符串（失败回退 raw bytes）、Struct/Map/Set→raw bytes。显式 type 仍可覆盖：`u8 i8 u16 i16 u32 i32 u64 i64 f32 f64 bool ptr bytes fstring name ftext`；`ftext` 通过 KismetTextLibrary::Conv_TextToString 解码（缺字符串表时 nil）。
- `ue.set(obj, propName, value[, type])` → bool。只支持 ≤8 字节标量；type 省略时按 size/值自动选整数或 float/double；支持显式基本数值类型。不修改数组/结构体整体。对位域 bool 属性建议用 `ue.get` 检查或 `mem.write` 位操作。
- `ue.functions(obj)` → 数组 `{name,address,depth}`（UFunction 来自 UStruct::Children）。
- `ue.function(obj, "FuncName")` → UFunction 地址或 nil。**注意 `function` 是 Lua 关键字**，必须写 `ue["function"](obj,"FuncName")`。
- `ue.get_function(obj, "FuncName")` → 同上（v0.14.0 新增别名，避免关键字）。
- `ue.call_raw(obj, fnAddr, paramsAddr)` → bool。封装 `UObject::ProcessEvent(obj, fnAddr, paramsAddr)`（内部 vtable[74]，SEH 保护）。参数内存由调用者用 `mem.alloc`/`mem.write` 构造：按 `ue.functions`/`ue.props(fn+0x50属性链)` 的 offset/size 自己 pack；返回后 mem.read 取 ReturnValue。这是后续通用 `ue.call` 的底层。
- `ue.call(obj, "FuncName", argsTable?, opts?) → ok, ret, outs`（v0.22.0 扩展）：
  自动读取 UFunction 参数 FProperty 链 + FFieldClass 类型名，pack 到临时 buffer 后 `CallObjectUFunction`；返回 `ok`、ReturnValue（无则 nil）、`outs` 表（所有非 ReturnValue 的 Out/非 const ref 参数）。
  - **标量按属性类型写入**：IntProperty=i32、FloatProperty=f32（传 Lua 整数也可）、DoubleProperty=f64、BoolProperty=bool、ObjectProperty*=ptr 等；也可显式 `{value=1,type="i32"}` / `"u64"` / `"f32"` / `"f64"` / `"ptr"` / `"bool"`。显式 `type="bytes"` + 等长 Lua 字符串可把原始字节写进任意参数。
  - **FString / FName / FText 输入**：`StrProperty` 自动把 Lua 字符串转为 UTF-16 FString 结构（16 bytes）；`NameProperty`（8 bytes）自动经 FNamePool 反查写入（v0.23.1）；`TextProperty`（16 bytes）传入 Lua 字符串时会调用 `UKismetTextLibrary::Conv_StringToText` 构造真正的 FText 再写入临时参数缓冲（v0.26.0）。`TArray<TextProperty>` 元素同样按字符串→FText 构造；找不到名字/转换失败会报错。`StructProperty` 仍按 raw bytes 传入（长度必须等于属性 size）。
  - **TArray 输入（v0.22.0）**：参数若是 `ArrayProperty`，传 Lua 数组表即可（如 `{unlockedArray}`）。支持简单元素：int/uint/int64/float/double/bool/枚举、Object/Class 指针、FString；`StructProperty` 元素要求每个元素是精确 `Inner.ElementSize` 字节的 Lua 字符串。`const TArray<T>&`（flags有 ConstParm+OutParm）视为输入。元素为 Name 暂不支持（需要 FName 反向查）。
  - **TArray 返回 / 输出**：ReturnValue 或 Out 参数若为 ArrayProperty，会自动读为 Lua 表（1-based，长度=num）；元素按 inner 类型转 number/address/string；结构体元素返回原始 bytes 字符串；`TextProperty` 元素尝试 FText 解码，失败回退 raw bytes。空 TArray 返回空表。
  - **Out / ref**：纯 OutParm（flags&0x100 且非 ConstParm）不需要在 args 里占位，调用后写入 `outs[参数名]`；非 const ReferenceParm 视为 in/out，需传初始值且也会回写 `outs`。`opts={rettype="f32"}` 仍可覆盖 ReturnValue 的标量解释类型。
  - 例：`local ok, rank = ue.call(pp, "GetSkillRank", {1})`；`local ok, arr = ue.call(pp, "GetCurrentSkillItemIDs")`；`local ok, ret, outs = ue.call(pp, "GetXPProgressInCurrentLevel")` → `outs.OutCurrent/outs.OutRequired`；`ue.call(pp,"HasAllSkillItems",{unlockedArray})`。
- **限制/注意**：TArray 输入缓冲区由我们临时分配，不保证与 UE 的 FArrayAllocator 相同——只建议把 TArray 传给 const 读取型参数（例如 HasAllSkillItems）；若被调函数会 add/remove/resize 输入数组，可能崩溃。当前代码把非 const TArray ref 当 in/out 输入，但这一路径未实测，应慎用。返回的 TArray 元素内存由 UE 分配，我们读出到 Lua 表后尚未调用 UE 的析构/释放（会有少量分配残留，避免每帧大量调用返回 TArray 的函数）。MapProperty/SetProperty/嵌套容器/Struct 字段级解析 尚未实现；直接 TextProperty 的字符串输入已支持(v0.26)；TArray<Struct> 只读成 raw bytes。

### verified via `ue_test.lua` (v0.14.0, 2026-12-25 23:45, PID10796)
```
ue_test find PlayerProgressSubsystem count=4
  obj=7FE88182CE80 name=BCS_PlayerProgressSubsystem class=Class
  obj=7FEBE1909000 name=GetPlayerProgressSubsystem class=Function
  obj=7FEF616BF000 name=Default__BCS_PlayerProgressSubsystem class=BCS_PlayerProgressSubsystem
  obj=7FEF616D5000 name=BCS_PlayerProgressSubsystem_2147482475 class=BCS_PlayerProgressSubsystem
ue_test props=57 ... get level=20 (prop off=24C size=4) coins=999
ue_test set same level ok=true
ue_test CurrentSkillItems off=300 data=140648929034016 n=5
ue_test functions=141
ue_test function GetSkillRank=140651078477120
ue_test call_raw GetSkillRank(1) ok=true ret=0
ue_test ue.call GetSkillRank {1} -> ok=true ret=0
ue_test ue.call SetSkillRank {1,0} -> ok=true ret=nil
ue_test ue.call GetSkillRank after set -> ok=true ret=0
ue_test get_function alias=140651078477120
```
（`GetSkillRank(1)` 当时返回 raw0 = Lv.1，说明 ProcessEvent 的整数返回也读到了。）

### v0.22.0 复杂参数实测（`ue_complex_test.lua`，PID22232，10:23:12）
```
ue_complex_test GetCurrentSkillItemIDs ok=true retType=table
ue_complex_test ids type=table n=5 vals=[2,1,1,1,1]
ue_complex_test GetCurrentSkillItems ok=true retType=table
ue_complex_test itemCount=5 firstNames=[BCS_SkillItemDataAsset_2147476175,...]
ue_complex_test GetXPProgressInCurrentLevel ok=true ret=nil outsType=table OutCurrent=125 OutRequired=125
ue_complex_test GetUnlockedSkillItems ok=true retType=table unlockedCount=3 ...
ue_complex_test HasAllSkillItems(unlocked array) ok=true result=true
ue_complex_test HasAllSkillItems(empty array) ok=true result=true
ue_complex_test GetDifficulty ok=true retType=number value=0
ue_complex_test GetCumulativeXPTable(difficulty) ok=true retType=table
ue_complex_test cumulativeXP type=table n=20 vals=[0,30,63,100,141,186,... ,1372]
ue_complex_test.lua -> OK
```
确认了 TArray<int32> / TArray<UObject*> ReturnValue、const TArray<UObject*> 输入、纯 Out int 参数、Enum 参数、type-aware 映射。`ue_test` 的旧标量用例在此之前已通过；`GetCumulativeXPTable` 第一次报错是测试脚本漏传 Difficulty，不是实现错误。错误消息 `%zu` 已改为 `%d`（build_v221 已重编，功能与已验收 build_v220 相同）。

### v0.23.1 实测（PID8856，`ue_name_text_test.lua`，10:47:53 / 10:48:10）
```
ue.fname('None') -> id=0 number=0
FName lookup built entries=102437
CurrentPlayerLevel type=IntProperty
UnlockedSkillItems / CurrentSkillItems type=ArrayProperty
SkillItemRanks type=MapProperty
regression ids=5 xpOK=true xpCurrent=125 xpRequired=125
handFText ItemName -> 双杯双饮
drinkObj=... name=DA_Drink_0010 (find) / BCS_DrinkDataAsset_... (glasses, DrinkName=地狱味美思)
Conv_NameToString('None' NameProperty) ok=true result=None
Conv_StringToName('DA_Drink_0010' FString) ok=true result=DA_Drink_0010
roundtrip NameToString(NameToString(Name)) ok=true equal=true
hand1 id=1 ... ItemName=查验
```
`errorLines=0`、`SEH=0`。KismetStringLibrary CDO 用 `ue.find("KismetStringLibrary")` 找到 class_name=KismetStringLibrary 的对象即可。UHT 的 FName 输入8字节=uint32 FNameIndex + int32 Number；`ue.fname("None")` 返回0号组件正常。FText 缺字符串表的字段会 decode失败返回nil；一些 CDO 的默认 FText 是 missing。

> 安全提示：v0.23.0 曾用 `"None"` 调 `IsDrinkUnlocked` 触发访问异常（SEH C0000005），导致该进程渲染保护关闭并需要重启游戏；不要用无效 FName 调不确定的游戏UFunction。v0.23.1 已改用纯的 KismetStringLibrary 往返验证。

## v0.31.2 3D/透视图片绘制（已实测）

- `ui.draw_image_quad(id, x1,y1, x2,y2, x3,y3, x4,y4[, r,g,b,a[, u0,v0,u1,v1[, subdiv=8]]])`（窗口 DrawList 内）：任意四角（p0→p1→p2→p3 对应 UV 的 (u0,v0)→(u1,v0)→(u1,v1)→(u0,v1)），内部求 square→quad 的 homography，分成 `subdiv×subdiv`（1..32）小四边形逐个 `AddImageQuad`。这样不是 ImDrawList 默认的 2 个仿射三角形，倾斜/梯形透视收缩正确。测试用 480x200 test_banner.png：屏幕梯形 `(480,150)(920,120)(1010,410)(420,440)`、12x12 细分，透视边明显正确。
- `ui.draw_image_3d(id, cx,cy,cz, w,h, yaw,pitch,roll[, r,g,b,a[, u0,v0,u1,v1[, subdiv=8]]])`：世界空间中心 `(cx,cy,cz)`、世界宽高 w/h、旋转角度（度：先 roll 绕局部 X，再 pitch 绕 Y，最后 yaw 绕 Z），四角用 PlayerController::ProjectWorldLocationToScreen 投影后同 homography 细分绘制。任一 corner 不可见/无 PC 返回 false；成功 true。仅写入窗口 DrawList（仍需在 `ui.window` 回调内调用；on_draw 机制未改）。
- `ui.project_world(x,y,z)` → `sx,sy,true` 或 nil；把任意世界坐标映射到屏幕，方便自己算 3D 顶点/写自定义 quad。
- 实测 build_v313/PID17704：`QUAD3D_TEST draw3d_ok=true project_center=680.0,538.96`。只读截图 `notes/v0.31.2_quad3d.png`：上半是 12x12 细分的屏幕梯形（边缘是连续斜线），下半是 world (0,-70,140)、60x25、yaw25 pitch12 roll-8 的透视图，3D 旋转/梯形收缩正常；无 Lua error/SEH。
- 说明：这是图像平面（billboard/贴片）的透视变换，不是任意 3D 网格/深度缓冲模型贴图；无 z-test。如需“穿透遮挡”可自行按提示决定绘制顺序（后画在上）。

## v0.31.3 新杯识别：A8 过滤旧轮残留（已实测）

- 问题：新一局开始时旧轮 3 个 `BCS_Glass` 对象仍存活到游戏主动清空，GUObjectArray 会短期出现 6/7 个玻璃杯，旧代码 `all.size()==3` 的 ready 门槛因此卡住。
- 区分字段：`drinkData+0xA8`（原有 `fieldA8`）是递增序号。实测（PID21512/build_v314）：`Glass A8 filter: raw=7 selected: ... A8=18 lat=-26 ... A8=17 lat=0 ... A8=16 lat=26`；更早的 6 只状态 old A8=9/10/11 vs new A8=12/13/14，清旧杯后剩下的正是 A8 最大的三个。
- 实现：`SelectNewestGlassSet(raw)` 在 `GlassesDiscoveryStep` 里从 raw 列表按 `fieldA8` 降序取 3 个（相同 A8 用 glass 指针 tie-break），随后按 lateral 排序。只有这 3 个进入 `g_glasses`、`game.glasses()`、UI 读数、绿框和 `game.set_cup` 的 slot；原 raw 6/7 个仍保留给 consumed 诊断日志。`raw.size() <= 3` 时原样使用。
- ready 判断现在用筛选后的 3 只：即便 raw 有 7 只，只要 A8 最大的三个 lateral 是 -26/0/+26 就立即 ready（`raw=7 selected ...` 后日志 `Glasses raw scan: 3 glasses`，用户实测读数正确“准了 牛逼”）。新增日志 `Glass A8 filter: raw=N selected: glass=... A8=... lat=...`（状态变化时才写）。
- 结果：不再等系统清旧杯；旧轮高残留期间直接显示新轮三杯度数。剩余依赖：如果未来版本 A8 不再递增，需要换 UObject 内部序号等字段验证。

## 待办（保留的小尾巴）
- 音视频基础控制已加（v0.30.4）：`video_pause/resume/is_paused/time` 已实现并实测暂停时间冻结/恢复推进。
- Hook 极端路径补测：静态 lock 与 trampoline 同开优先级、25ms busy 回退、卸载瞬间在途调用。
- `.webm` 已实测 `sample-10s-360p.webm` 可播（640×360，约15fps，10.22s，NV12，音频 48k 双声道16bit）；其他 WebM 编码未逐一测，不保证。
- 功能面到 v0.31.3 基本封版；后续以**实际玩法脚本 + 修 bug**为主。

## v0.31.1 ESP：真 world→screen 投影（已实测）

- 不再用静态比例。C++ 从 GUObjectArray 找 `BP_PlayerController_MainGame_C` 实例，用 `FindGlassFunction` 找 `ProjectWorldLocationToScreen`，按动态读取的 UFunction 参数布局（`WorldLocation@0/24, ScreenLocation@24/16, bPlayerViewportRelative@40, ReturnValue@41, total=42`）通过 `ProcessEvent` 调用；失败回退旧静态映射。
- 世界坐标来自玻璃杯 RootComponent `+0x110/+0x118/+0x120`（double FVector，实测三杯为 `(-26,-140,141)/(0,-140,141)/(26,-140,141)`）。屏幕投影实测 `(443.82,388.88)/(638.00,388.88)/(832.18,388.88)`，以屏幕中心对称。
- 绿框世界空间范围（由旧校准换算）：`top=RootZ-5.68, bottom=RootZ-18.79, halfWidth=5.06`，每杯 5 次投影得到中心/上下/左右，透视和分辨率变化自动跟随；标签/角标/颜色不变。日志：`ESP: projection layout world=0/24 screen=24/16 rel=40 ret=41 total=42 valid=1`、`ESP: projection active cup=0 center=(443.8,388.9) box=(406.0..481.6 x 431.3..529.3)`。
- 只读截图（窗口从 1278x757 改为 1362x804 后）：三只杯子绿框都贴合杯身，标签正常（`notes/v0.31.1_esp_projected.png`）。无 Lua error/SEH。
- 已知：仅当场上恰好 3 个杯时画绿框（原规则）；projection 调用每帧每杯 5 次；若 PC 未找到/回退时用旧静态公式。

## 高端 / 极少人用（已踢出 backlog，不排期，不做也完全不影响使用）
- UE 高级数据：Map/Set/嵌套容器、struct 字段级递归、TArray 返回内存释放、非 const TArray 修改型调用、TArray/struct 写回、FText 临时引用释放（仅少量泄漏）。
- 高级音视频：seek、音量、播放速度、字幕、硬件 DXVA、所有 WebM 编码兼容、最近邻缩放质量、录音/录屏、长视频整段 PCM 的内存优化、独立音频 API。
- UI 花活：自动 DPI/多分辨率适配（style_var 可手动调）、GIF 暂停/指定帧/速度、SVG、离屏渲染、Table 排序状态/多选、任意 Unicode 范围表接口。
- 输入进阶：后台全局热键、原始输入、所有虚拟键逐一验证（相对鼠标移动已在 v0.30.4 实现）。
- 脚本超时/指令预算/签名校验/沙箱（之前按用户要求暂缓）。
- 通用函数 hook / 任意内存写入 hook（**不能对所有内存都 hook**：现有 hook 是固定代码点 inline cave；通用化需长度反汇编+ trampoline；硬件断点只有 DR0-DR3/线程且需逐线程，页保护单步不适合全内存监控。`mem.read/write` 是直接读写不是 hook。）

当前可写 `on_draw + ui + DrawList/style + timers/events + input + fonts/images + ue.* + game + mem` 脚本。
