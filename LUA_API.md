# PGST Mod Lua API

适用于 PGST Mod **v0.31.8**，内置 Lua 5.5.1，Windows x64。

本文按功能组织，只描述当前有效的 API。版本改动和构建记录见 [`dll/README.md`](dll/README.md)。

## 目录

- [开始使用](#开始使用)
- [`pgst.*` 脚本运行时](#pgst-脚本运行时)
- [事件](#事件)
- [`game.*` 游戏数据](#game-游戏数据)
- [`ui.*` ImGui 界面](#ui-imgui-界面)
- [图片 / GIF / 纹理](#图片--gif--纹理)
- [绘制（DrawList）](#绘制drawlist)
- [视频与音频](#视频与音频)
- [`input.*` 输入](#input-输入)
- [`ue.*` UE 反射](#ue-ue-反射)
- [`mem.*` 内存](#mem-内存)
- [已知限制与注意](#已知限制与注意)

## 开始使用

Lua 5.5.1 已编入 `PukeyTrainerOverlay.dll`（源码在 `vendor/lua-5.5.1/`）。

脚本和配置在同一个目录，默认是 `C:\Users\Public\PGSTMod\`（可在游戏「杂项」页改配置路径；脚本目录跟随配置文件所在目录）。

```text
C:\Users\Public\PGSTMod\
├─ config.ini
├─ demo.lua
├─ assets\
└─ lib\
```

- 脚本是目录下的 `*.lua`，每个脚本有独立的 Lua state。标准库可用（math/string/table/utf8/coroutine/os/io/debug/package 等）。
- 注入或点「重新扫描脚本」时按文件名扫描全部脚本；**新扫描到的脚本默认 `autoRun=0`，不会自动执行**。
- `config.ini` 的 `[scripts]` 段决定哪些脚本随后自动运行：

  ```ini
  [scripts]
  demo.lua=1
  ```

  `1` = 注入时自动运行，`0` = 不自动运行。重新扫描时，ini 中不存在的 `.lua` 条目会被移除。
- 「脚本」页每一行有状态、启动自动执行、执行、停止、重载。停止/重载会移除该脚本的 timer、事件、按键绑定、`on_draw` 并释放它加载的音视频。
- `package.path` 会加入脚本目录及其 `lib\`、`lib\?/init.lua`，可 `require("inspect")` / `require("dkjson")` / `require("lib.xxx")`。
- `print(...)` 和 `pgst.log(...)` 输出到脚本页的日志框和 `PukeyTrainerOverlay.log`。

最小示例：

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
      clicks = clicks + 1
      pgst.log("clicked " .. clicks)
    end
  end, { x = 500, y = 120, w = 410, h = 230 })
end)
```

`on_draw` 的回调每帧在 ImGui 帧内、原版主面板之后执行；`ui.window` 内部用 `pcall` 调用回调，出错也不会泄漏 ImGui 窗口栈。

---

## `pgst.*` 脚本运行时

| 函数 | 说明 |
|---|---|
| `pgst.log(...)` / `print(...)` | 写脚本日志；多个参数用制表符连接 |
| `pgst.on_draw(fn)` / `pgst.on_tick(fn)` | 注册每帧回调；`on_tick` 为同义函数 |
| `pgst.after(ms, fn)` | 一次性 timer，返回 timer id |
| `pgst.every(ms, fn)` | 周期 timer，返回 timer id（1ms..24h） |
| `pgst.cancel(id)` | 取消 timer，返回 bool |
| `pgst.key_down(vk)` | 轮询 Win32 虚拟键是否按下（如 `0x77` = F8） |
| `pgst.on_key(vk, fn)` | 游戏窗口在前台、按键从抬起到按下时调用 `fn(vk)` |
| `pgst.version()` | 返回 DLL 的 Lua 版本字符串，例如 `"0.31.8-lua"` |
| `pgst.scripts_dir()` | 返回脚本/配置目录（不带末尾反斜杠） |
| `pgst.now()` | 返回 `GetTickCount64()` 毫秒数 |
| `pgst.set_main_visible(bool)` / `pgst.get_main_visible()` | 隐藏/显示原版 PGST Mod 主面板 |

- timer 和回调随脚本停止/重载一起清理。
- 回调抛错会写日志并移除该 timer/事件；其它脚本不受影响。
- `ui.set_main_visible` / `ui.get_main_visible` 是上表同名函数的别名。
- `pgst.on_key` 和 `input.on_key` 是同一个功能；`pgst.on_event` 是事件回调，见下一节。

## 事件

```lua
local token = pgst.on_event("round_state_changed", function()
  local s = game.state()
  pgst.log("turn=" .. tostring(s and s.turn))
end)
```

`pgst.on_event(name, fn)` 目前支持：

| 事件 | 回调参数 | 触发时机 |
|---|---|---|
| `round_state_changed` | 无 | `game.state()` 任意字段变化后 |
| `phase_changed` | `old, new` | `phase` 变化 |
| `turn_changed` | `old, new` | `turn` 变化 |
| `game_phase_changed` | `old, new` | `in_game` 变化，值为 `0/1` |
| `first_cheer_changed` | `old, new` | `first_cheer_done` 变化 |
| `event_scene_changed` | `old, new` | `event_scene` 变化 |
| `fam_rule_gauge_changed` | `old, new` | `fam_rule_gauge` 变化 |
| `cups_ready` | 无 | 三只杯子洗牌结束、停稳 |
| `cups_lost` | 无 | 杯子开始移动/洗牌、不再稳定 |
| `hand_changed` | `count` | 当前手牌数组内容变化 |
| `progress_changed` | 无 | level/xp/alcohol_max/initial_hand/hand_limit/lp/coins 任一变化 |
| `mouse_moved` | `x, y` | 游戏前台时系统鼠标坐标变化 |
| `mouse_wheel` | `delta` | 收到的鼠标滚轮增量（一般一档 ±120） |
| `drink` | `side, current` | 酒量写入之后；`side` 0=我方 1=对面 |
| `before_drink` / `drink_before` | `side, value` | 酒量**写入前**的覆盖 hook；见下 |

### `before_drink` / `drink_before`

在游戏线程、真正执行 `mov [..], eax` 之前触发。

```lua
pgst.on_event("before_drink", function(side, value)
  if side == 1 then return value + 3 end  -- 返回数字：覆盖即将写入的值
  return nil                               -- 返回 nil：不修改，保持候选值
end)
```

- `value` 是候选值：第一个回调收到的是游戏原值，之后收到上一个回调的返回值。
- 返回数字会覆盖即将写入的值（自动夹到 0..9999）；返回 nil/非数字保持候选值。
- 多个回调按注册顺序链式执行。
- 回调运行在**游戏线程**，**不能调用 `ui.*`**（会报错，可用 `pcall` 捕获）；`pgst.log`、`game.*`、`ue.*`、`mem.*`、`input.*` 等可用。
- hook 最多等 Lua 锁 25ms；拿不到锁会按原值写入并记日志，不会卡死游戏线程。
- 原版 UI 的静态 lock 在 hook 之后写入，所以静态 lock 的优先级仍更高。

`drink` 是写入后的通知，由渲染线程派发，可以正常调用 `ui.*`。`before_drink` 回调抛错会被移除，但其它回调继续。

### 对局状态事件补充

`game.state()` 可随时读取当前值；以上 `*_changed` 事件的 `old/new` 是数值，布尔字段用 `0/1`。`round_state_changed` 没有参数，触发顺序是字段事件之后。详情见 [`game.state()`](#对局状态)。

## `game.*` 游戏数据

### 对局状态

`game.state()` / `game.round_state()` 返回 `nil`（子系统尚未扫描到）或下表：

| 字段 | 类型 | 含义 |
|---|---|---|
| `phase` | number | 阶段/等级；HUD 等级 = `phase + 1`，不是每回合都变 |
| `turn` | number | 当前回合的 0 基编号；HUD `TURN = turn + 1`；新一场从 0 开始 |
| `in_game` | boolean | 拼酒是否进行中 |
| `first_cheer_done` | boolean | 本场是否完成首次干杯；每场只 `false→true` 一次 |
| `event_scene` | boolean | 是否在事件/剧情场景 |
| `fam_rule_gauge` | number | 梵诡相关计数，实测随进度变化、归零 |
| `subsystem` | number | `BCS_MainGameSubsystem` 对象地址 |

```lua
local s = game.state()
if s and s.in_game then
  pgst.log(string.format("phase=%d turn=%d gauge=%d", s.phase, s.turn, s.fam_rule_gauge))
end
```

`subsystem` 可配合 UE 调用，例如 `ue.call(s.subsystem, "GetCurrentRoundNumber")`（返回当前「轮」数；HUD 轮次 = 返回值 + 1，不要与 `turn` 混淆）。

### 酒量

| 函数 | 说明 |
|---|---|
| `game.you()` / `game.femme()` / `game.side("you"｜"femme"｜0｜1)` | 返回 `{current, previous, max, busted, is_busted, pct, address}`；未扫描到返回 nil |
| `game.set_current(side, value)` | 立即设当前酒量，返回 bool |
| `game.set_max(side, value)` | 立即设酒量上限，返回 bool |
| `game.lock_current(side, value)` | 持续锁定当前酒量；`value=nil` 解锁 |
| `game.lock_max(side, value)` | 持续锁定上限；`value=nil` 解锁 |

`side` 也可以写 `0`（我方）或 `1`（对面）；`busted` 是原始数字标记，`is_busted` 是 boolean。

### 成长

- `game.progress()` → `{level, xp, alcohol_max, initial_hand, hand_limit, lp, coins}`，未扫描到返回 nil。
- `game.set_progress(key, value)` → bool；只改一次，不持续锁定（持续锁定用原版 UI 的勾选）。

### 杯子

- `game.glasses()` → 1 基数组，元素：
  `{slot, alcohol, final_alcohol, result_alcohol, glass, drink_data, opened, known, focused}`。
  返回按 A8 递增序号过滤后的当前三只杯。
- `game.set_cup(slot1to3, degree)` → bool
- `game.reveal(bool)` — 设置「强制已查验」开关

### 手牌

- `game.hand()` → 数组，元素 `{slot, id, name, asset}`。
- `game.hand_add(id)`、`game.hand_remove(slot1based)`、`game.hand_replace(slot1based, id)`
- `game.hand_clear()` → 移除张数；`game.hand_set({id1, id2, ...})` → 实际添加数

### 酒诡卡

- `game.skills()` → 数组，元素 `{id, name, unlocked, rank, state}`；`state`：0=未解锁，1=Lv.1，2=Lv.2，3=Lv.3，4=Lv.MAX；`rank` 是 0 基原始 rank。
- `game.set_skill_state(id, state)` → bool
- `game.set_all_skills_max()` — 全解锁并升满

### 刷新

- `game.refresh()` — 触发游戏 UI 的 Notify + SyncHandCards。

## `ui.*` ImGui 界面

所有 `ui.*` 只能在脚本的渲染/回调上下文使用；`before_drink` 回调中不可用。UI 使用和原版相同的 ImGui Context，Lua 窗口独立存在，隐藏原版主面板后仍显示。

### 窗口与坐标

```lua
ui.window(id, title, function()
  ui.text("内容")
end, { x = 40, y = 120, w = 360, h = 240 })
```

`opts` 可含：`x, y, w, h, no_titlebar, no_resize, no_move, no_collapse, auto_resize, no_background, no_inputs, menu_bar, lock_pos`。  
窗口 ID 由 `title###pgst_lua_<id>` 生成，`id` 要稳定；默认有标题栏、可拖动。`lock_pos=true` 时位置固定。

| 函数 | 说明 |
|---|---|
| `ui.window_rect()` | 当前窗口的 `x, y, w, h`（屏幕坐标） |
| `ui.text_size(s[, font_size])` | 返回 `w, h` |
| `ui.cursor_screen_pos()` / `ui.set_cursor_screen_pos(x, y)` | 取/设布局光标屏幕位置 |
| `ui.client_to_screen(x, y)` | 客户端坐标 → 系统屏幕坐标 `sx, sy`（失败 nil）；用于和 `input.mouse_*` 对齐 |
| `ui.dummy(w[, h])` / `ui.available_size()` | 占位、当前可用宽高 `w, h` |

### 基础控件

| 函数 | 说明 |
|---|---|
| `ui.text(s)`、`ui.colored_text(r,g,b,a,s)` | 文本 |
| `ui.button(label[, width])` → clicked | 按钮（松开时 true） |
| `ui.checkbox(label, value)` → newbool | 复选框 |
| `ui.input_int(label, value[, step])` → newvalue | 整数输入 |
| `ui.input_float(label, value)` → newvalue | 浮点输入 |
| `ui.slider_int(label, value, min, max)` / `ui.slider_float(...)` | 滑块 |
| `ui.drag_int(label, value, speed[, min, max])` / `ui.drag_float(...)` | 拖动输入 |
| `ui.input_text(label, value)` → string | 单行文本 |
| `ui.input_text_multiline(label, value[, w, h])` → string | 多行文本，默认 w=-1 h=80，上限 8192 字节 |
| `ui.combo(label, index0, items)` → index0 | 下拉框，0 基索引 |
| `ui.progress(fraction[, overlay_text])` | 进度条 |
| `ui.selectable(label[, selected])` → clicked | 可选中项 |
| `ui.radio_button(label, active)` → clicked | 单选项（active 自己维护） |
| `ui.listbox(label, index0, items[, heightItems=-1])` → index0 | 列表框，0 基 |
| `ui.color_edit(label, r, g, b, a)` | 返回 `r, g, b, a, changed` |
| `ui.plot_lines(label, values, opts)` / `ui.plot_histogram(...)` | 折线/柱状图；opts：`{w,h,scale_min,scale_max,overlay,color={r,g,b,a}}` |

布局/查询：`ui.separator()`、`ui.spacing()`、`ui.new_line()`、`ui.same_line([offset[,spacing]])`、`ui.tooltip(text)`、`ui.is_item_hovered()`、`ui.is_item_active()`、`ui.is_item_clicked([mouseButton=0])`。  
`ui.button` 是松开时触发；`is_item_clicked` 是按下时为 true，两者同用会各触发一次，这是 ImGui 语义。

### 容器、ID、禁用

- `ui.tree(label, fn[, default_open])`：展开时执行 fn，自动成对 TreePop。
- `ui.collapsing_header(label, fn[, default_open])`
- `ui.child(id, w, h, fn[, border])`：BeginChild/EndChild 回调式。
- `ui.push_id(id_or_number, fn)`：PushID → fn → PopID。
- `ui.disabled(disabled_bool, fn)`：BeginDisabled/EndDisabled 自动成对。

### 标签页、表格、菜单、弹窗

- `ui.tab_bar(id, fn)` + `ui.tab_item(label, fn)`：id/label 直接作为 ImGui 稳定 ID；同一 tab_bar 内 label 唯一（可用 `"标题###稳定id"`）。
- `ui.table(id, columns, fn[, opts])`：`columns` 可为列数或列名数组。回调里：`ui.table_headers_row()`、`ui.table_next_row()`、`ui.table_next_column()`、`ui.table_set_column(i)`、`ui.table_column_count()`；列设置：`ui.table_setup_column(label, width)`。
  - `opts`：`borders, resizable, row_bg`（默认 true）、`scroll_x, scroll_y, hideable, sortable, sizing_fixed_fit, sizing_stretch, flags`；列宽 >0 固定，<0 Stretch。
- `ui.menu_bar(fn)`（需窗口 `menu_bar=true`）、`ui.main_menu_bar(fn)`、`ui.menu(label, fn[, enabled])`、`ui.menu_item(label[, selected[, enabled]])` → clicked。
- `ui.open_popup(id[, flags])`、`ui.is_popup_open(id[, flags])`、`ui.popup(id, fn[, windowFlags])` → bool、`ui.close_current_popup()`。
- `ui.open_modal(title)`、`ui.modal(title, fn)` → bool、`ui.close_modal(title)`：`open_modal` 后在同一窗口状态里调用 `modal`。

### 字体

- `ui.load_font(path[, size[, cjk[, extraChars]]])` → font handle 或 nil。
  默认 size=18、cjk=true（使用中文字符范围）；`extraChars` 是可选的额外字符字符串；相同 path+size+mode 缓存复用。**脚本加载时调用一次，不要在 on_draw 每帧加载。**
- `ui.with_font(font, size_or_0, fn)`：在 `fn` 内 PushFont/PopFont；size=0 保持当前字号。
- `ui.current_font()` → 当前 font handle。
- `ui.set_default_font(font_or_nil)`：设置/恢复默认字体（全局，谨慎）。

### 样式

- `ui.style_color(nameOrIndex, r, g, b, a)`：改 ImGui 全局 Style 颜色（同时影响原版面板）。支持常见 ImGuiCol 名称（如 `WindowBg`、`FrameBg`、`Button`、`Tab`、`TableHeaderBg`、`TextSelectedBg`、`PlotLines` 等）或数字索引。
- `ui.style_var(name, value)`：支持标量/向量样式。例：`ui.style_var("WindowRounding", 6)`、`ui.style_var("ItemSpacing", {x=6,y=6})`、`ui.style_var("FramePadding", 6, 4)`。
  支持 `WindowPadding / WindowMinSize / WindowTitleAlign / FramePadding / ItemSpacing / ItemInnerSpacing / CellPadding / TouchExtraPadding / ...` 等向量，以及 `Alpha / DisabledAlpha / WindowRounding / ChildRounding / FrameRounding / PopupRounding / ScrollbarSize / GrabMinSize / ...` 等标量。

## 图片 / GIF / 纹理

- `ui.load_image(path)` → 整数 image id / nil。WIC 解码 PNG/JPG/BMP/GIF 为 RGBA 纹理；同路径缓存。**加载时调用一次，不要每帧加载。**  
  路径用 `pgst.scripts_dir()` 拼接，例如 `pgst.scripts_dir() .. "\\assets\\test_banner.png"`。
- `ui.image(id[, w[, h]])`：当前布局放图片，只给 w 按比例算 h。
- `ui.image_button(id, w, h[, str_id])` → clicked；同一行多个图片按钮传唯一 str_id。
- `ui.draw_image(id, x, y, w, h[, r, g, b, a[, rounding]])`：当前窗口 DrawList 绝对坐标绘制。
- `ui.image_size(id)` → `w, h`。
- `ui.load_gif(path)` → id：GDI+ 解码全部帧并按 delay 循环；`ui.gif_frame_count(id)` 返回帧数（静态为 0）。
- `ui.create_texture(width, height, rgbaBytes)` → id：内存 RGBA 字节建 IMMUTABLE 纹理（有 16M 像素/尺寸上限）。
- `ui.draw_image_uv(id, x,y,w,h, u0,v0,u1,v1[, r,g,b,a[, rounding]])`：UV 裁剪，UV 范围 0..1（可重复/超出）。
- `ui.draw_image_sliced(id, x,y,w,h, left,right,top,bottom[, r,g,b,a])`：九宫格；border 单位=源图素。
- `ui.draw_image_quad(id, x1,y1, x2,y2, x3,y3, x4,y4[, r,g,b,a[, u0,v0,u1,v1[, subdiv=8]]])`：任意四边形 + homography 透视细分；p0→p1→p2→p3 对应 UV 的 (u0,v0)→(u1,v0)→(u1,v1)→(u0,v1)；`subdiv` 1..32。
- `ui.draw_image_3d(id, cx,cy,cz, w,h, yaw,pitch,roll[, r,g,b,a[, u0,v0,u1,v1[, subdiv=8]]])`：世界空间中心、世界宽高、角度（度）；四角通过 `ProjectWorldLocationToScreen` 投影；不可见/没有 PlayerController 返回 false。
- `ui.project_world(x, y, z)` → `sx, sy, true` 或 nil；世界坐标转屏幕坐标（自行计算自定义 3D 顶点用）。

图片纹理全局缓存到 DLL 卸载；重新扫描脚本不会重复解码。`draw_image_*` 都要在 `ui.window` 的绘制上下文内调用。

## 绘制（DrawList）

坐标为当前窗口 DrawList 的绝对屏幕坐标；颜色都是 `r,g,b,a`。

| 函数 | 说明 |
|---|---|
| `ui.draw_line(x1,y1,x2,y2, r,g,b,a[, thickness])` | 线 |
| `ui.draw_rect(x1,y1,x2,y2, r,g,b,a[, thickness[, rounding]])` | 空心矩形 |
| `ui.draw_rect_filled(x1,y1,x2,y2, r,g,b,a[, rounding])` | 实心矩形 |
| `ui.draw_rect_gradient(x1,y1,x2,y2, topR,topG,topB,topA, bottomR,bottomG,bottomB,bottomA)` | 上下渐变矩形 |
| `ui.draw_circle(cx,cy,r, r,g,b,a[, thickness[, segments]])` / `draw_circle_filled` | 圆 |
| `ui.draw_triangle(x1,y1,x2,y2,x3,y3, r,g,b,a[, thickness])` / `draw_triangle_filled` | 三角形 |
| `ui.draw_polyline({{x1,y1},{x2,y2},...}, r,g,b,a[, thickness[, closed]])` | 折线 |
| `ui.draw_text(x, y, r,g,b,a, text[, font_size])` | 文字；`font_size=0` 用默认字号 |
| `ui.with_clip_rect(x1,y1,x2,y2, fn[, intersectBool=true])` | 在 fn 内裁剪 DrawList 绘制 |
| `ui.draw_image*` | 见上一节 |

示例：先取 `ui.cursor_screen_pos()` / `ui.available_size()`，画背景/边框/文字，再 `ui.dummy(w,h)` 占位，之后普通控件不会重叠。

## 视频与音频

### 视频

- `ui.load_video(path[, maxDim=960])` → id / nil。Media Foundation 解码（H.264 等 MP4；WebM 支持取决于系统 MF 组件）。视频以 NV12 解码后自写转 BGRA。`maxDim>0` 时若源尺寸更大，会按 2 的幂整倍采样缩小纹理；`maxDim=0` 保持源尺寸。加载并不自动播放。
- `ui.video_play(id)` → bool：从头开始（seek 0 + 解码首帧 + 播放音频轨）。`ui.video_stop(id)`。`ui.video_set_loop(id, bool)`（默认 true；到末尾自动从头）。
- `ui.video_pause(id)` / `ui.video_resume(id)` → bool；`ui.video_is_playing(id)`、`ui.video_is_paused(id)`。
- `ui.video_time(id)` → 最近解码帧时间戳（秒，暂停时冻结）；`ui.video_duration(id)` → 秒；`ui.video_size(id)` → `w,h`。
- `ui.video(id, x,y,w,h[, r,g,b,a])`：DrawList 绝对坐标绘制当前帧；`h` 省略按源比例。`ui.video_image(id[, w[, h]])`：普通 ImGui 图片布局。
- 视频在每帧 `LuaPollVideos` 里按帧时间戳推进；暂停/恢复会调整下一帧的计划时间并调用 `waveOutPause/Restart`。

### 独立音频

- `ui.load_audio(path)` → id / nil：纯音频（例如 `.mp3`），无需视频轨。Media Foundation 整段解码为 PCM 后缓存；文件不存在/解码失败返回 nil 并写日志。
- `ui.audio_play(id[, startSeconds])` → bool：从 `startSeconds` 秒开始（默认 0）；按 PCM block 对齐；负数为 0，等于/超过时长按 0 处理。`startSeconds` 只影响这一次起始；如果循环，播完回到整首 0 秒。
- `ui.audio_stop(id)`；`ui.audio_set_loop(id, bool)`（默认 true）。`ui.audio_is_playing(id)`、`ui.audio_duration(id)`。
- `ui.audio_pause(id)` / `ui.audio_resume(id)` → bool；`ui.audio_is_paused(id)`。
- `ui.audio_seek(id, seconds)` → bool：在**播放中或暂停中**跳到指定秒数，并保持原播放/暂停状态；未在播放时返回 false。要直接另起一遍用 `ui.audio_play(id, seconds)`。

**video / audio 的共同约定**

- 两个 id 共用同一张媒体表；`audio_*` 是 `video_*` 同一组底层函数的别名。因此 `video_play/stop/set_loop/is_playing/is_paused/duration` 也接受 audio id；但 `video_image/video` 仅用于带纹理的视频，纯 audio 不显示画面。`video_time`/`video_size` 对纯音频无意义。
- `audio_set_loop(id,false)` 播完后 `is_playing` 变 false；再播需要 `audio_play`。循环为 true 时 DLL 的 waveOut 缓冲区播完自动从 0 重启。
- 每个媒体条目的 owner 是加载它的 Lua state：脚本停止/重载会停止并释放。游戏窗口最小化时 DLL 会停止所有音视频；恢复窗口后需要 Lua 再次调用 `play`（否则保持停止）。
- 音频 PCM 全部缓存在内存，首次切到一首歌会同步解码（长歌可能卡一下）；同一路径重复加载返回同一 id。1080p 视频解码负担更重，使用低分辨率视频或 `maxDim` 更稳。

## `input.*` 输入

所有发送类输入只在 `GetForegroundWindow() == 游戏窗口` 时生效（`key_up`/`mouse_up` 例外，始终允许释放）；否则返回 false。`*_tap/click` 会用 pending release 队列在 hold 到期后自动松开。

### 键盘

| 函数 | 说明 |
|---|---|
| `input.is_foreground()` | 游戏窗口当前是否前台 |
| `input.is_key_down(vk)` | 轮询当前是否按下（不要求注册回调） |
| `input.key_down(vk)` / `input.key_up(vk)` | SendInput 按下/松开 |
| `input.key_tap(vk[, hold_ms=60])` | 按下并在 hold_ms 后自动松开 |
| `input.on_key(vk, fn)` | 同 `pgst.on_key`：游戏前台、上升沿触发 `fn(vk)` |

`vk` 为 Win32 虚拟键码，如 F8=0x77、F9=0x78、F10=0x79。

### 鼠标

`button`：1=左，2=右，3=中，4=侧键1(XBUTTON1)，5=侧键2(XBUTTON2)。

| 函数 | 说明 |
|---|---|
| `input.mouse_pos()` | 系统屏幕坐标 `x, y` |
| `input.mouse_move(x, y)` | SetCursorPos 绝对移动（需前台） |
| `input.mouse_move_relative(dx, dy)` / `mouse_move_rel` | SendInput 相对移动（需前台，返回 bool） |
| `input.mouse_down([button])` / `input.mouse_up([button])` | 按下/松开 |
| `input.mouse_click([button[, hold_ms=60]])` | 按下+延迟自动松开 |
| `input.mouse_wheel(notches)` | 滚轮，正=上，负=下 |
| `input.is_mouse_down([button])` | 是否按下 |
| `input.on_mouse(button, fn)` | 游戏前台、按键上升沿回调 `fn(vk)`；`vk`：左1、右2、中4、侧键1=5、侧键2=6 |

### 输入能力边界

- 支持 1..255 的虚拟键码（常见字母、数字、F 键、方向键、修饰键）；extended keys 会带 `KEYEVENTF_EXTENDEDKEY`。极短的点击可能被逐帧的 GetAsyncKeyState 轮询漏掉；长按只触发一次上升沿。
- 鼠标坐标是绝对系统屏幕坐标，不是游戏原始鼠标输入；无手柄/触摸/IME 文本/全局原始输入。
- 不能绕过管理员权限/UIPI：游戏权限更高且 DLL 未提升时 SendInput 可能被丢弃。
- `mouse_wheel` 事件在新版 DLL 中由 `on_event("mouse_wheel", fn)` 监听；输入 API 里另有 `input.mouse_wheel(notches)` 是发送滚动。

## `ue.*` UE 反射

无需硬编码类名，直接扫进程内 UE5 GObjects / FProperty / UFunction。

| 函数 | 说明 |
|---|---|
| `ue.name(obj)` | UObject 名称（可能含全路径） |
| `ue.class_name(obj)` | UClass 名称 |
| `ue.class(obj)` | UClass 地址 |
| `ue.fname(text)` | 解析 FName，返回 `componentIndex, number` 或 nil；支持尾部 `_N` 数字 |
| `ue.find(namePattern[, classPattern[, limit]])` → 数组 | 不区分大小写子串匹配；`namePattern=nil` 不过滤名字；limit 默认 32、最大 512；返回 1 基地址数组 |
| `ue.props(obj)` → 数组 | 每项 `{name, type, offset, size, array_dim, flags, class, address}`，沿 Super 链 |
| `ue.functions(obj)` → 数组 | 每项 `{name, address, depth}` |
| `ue.function(obj, "FuncName")` | UFunction 地址（Lua 关键字 `function`，用 `ue["function"](...)` 或别名 `ue.get_function`） |
| `ue.get_function(obj, "FuncName")` | 同上，避免关键字别名 |
| `ue.get(obj, propName[, type])` | 按 FFieldClass 类型自动读；见下 |
| `ue.set(obj, propName, value[, type])` | 写 ≤8 字节标量，返回 bool；不整体写数组/结构体 |
| `ue.call_raw(obj, fnAddr, paramsAddr)` | 底层 ProcessEvent 封装，返回 bool；参数缓冲自行用 `mem.alloc/read/write` 构造 |
| `ue.call(obj, "FuncName", args?, opts?)` | 自动打包参数并返回 `ok, ret, outs` |

`ue.get` 类型：Int/Float/Double→number，Bool→bool，Object→地址 number，ArrayProperty→Lua 表，NameProperty→字符串，Str→FString，TextProperty→经 KismetTextLibrary 解码的字符串（失败回退 raw bytes），Struct/Map/Set→raw bytes。显式 type 可用 `u8 i8 u16 i16 u32 i32 u64 i64 f32 f64 bool ptr bytes fstring name ftext` 覆盖。

`ue.call`：

```lua
local ok, rank = ue.call(pp, "GetSkillRank", {1})
local ok, arr = ue.call(pp, "GetCurrentSkillItemIDs")
local ok, ret, outs = ue.call(pp, "GetXPProgressInCurrentLevel")
-- outs.OutCurrent / outs.OutRequired
```

- 标量按属性类型写：Int→i32、Float→f32、Double→f64、Bool→bool、Object→ptr；也可传 `{value=1, type="i32"}` 等，`type="bytes"` + 等长字符串可写原始字节。
- StrProperty 接受 Lua 字符串，自动转 UTF-16 FString；NameProperty 自动经 FNamePool 反查；TextProperty 字符串会自动调用 `Conv_StringToText` 构造 FText；StructProperty 按 raw bytes 长度必须等于属性 size。
- 输入 TArray：传 Lua 数组。支持整数/浮点/bool/枚举/对象指针/FString；Struct 元素必须是精确 Inner.ElementSize 字节的字符串；Name 元素暂不支持；const TArray<T>& 作为输入安全，非 const TArray 可能触发扩容，**慎用**。
- 返回 TArray：自动读成 1 基 Lua 表；Out/ref 参数会在 `outs[参数名]`；`opts={rettype="f32"}` 可覆盖返回标量解释类型。
- TArray 返回内存由 UE 分配，当前只读出到 Lua，不调用 UE 析构；别每帧大量调用返回 TArray 的函数。Map/Set/嵌套容器/结构体字段级解析未实现；TArray<Struct> 只读 raw bytes。
- **不要用无效 FName 调不确定的 UFunction**：历史测试用 `"None"` 调某函数曾触发访问异常。`ue.call` 只建议调用已知签名和已知参数。

## `mem.*` 内存

不加地址白名单，全部进程内存可读写。

| 函数 | 说明 |
|---|---|
| `mem.read(addr, type)` | type：`u8 i8 u16 i16 u32 i32 u64 i64 f32 f64 bool ptr`；失败 nil |
| `mem.write(addr, type, value)` | 写入，返回 bool |
| `mem.read_bytes(addr, len)` / `mem.write_bytes(addr, str)` | 原始字节，读失败 nil / 写返回 bool |
| `mem.read_cstr(addr[, max])` / `mem.read_wstr(addr[, chars])` | 读 C 字符串/宽字符串，返回 UTF-8 Lua 字符串 |
| `mem.chain(ptr, off1, ...)` | 每级 `p = *(uintptr_t*)p; p += off`，返回最终地址 |
| `mem.alloc(size)` / `mem.free(addr)` | VirtualAlloc/VirtualFree |
| `mem.scan(pattern[, limit=16])` | 主模块内 AOB 扫描（pattern 支持 `??`），返回 1 基地址表 |
| `mem.base()` / `mem.self()` / `mem.pid()` | 主模块基址 / DLL 基址 / PID |

### 数值扫描

- `mem.first_scan(type, value[, opts])` → count（别名 `mem.scan_value`）：扫所有已提交可写页。`type`：`i8 i16 i32 i64 u8 u16 u32 u64 f32 f64`（以及 `int/dword/float/double/ptr` 等别名）。
  - `opts={min=,max=,align=,limit=,writable_only=,all=}`；默认 align=类型大小、limit=500000、writable_only=true；`all=true` 扫所有可读页（慢很多）。
  - 达到 limit 时 `mem.scan_truncated()` 为 true；首扫是同步的，全可写页约数秒。
- `mem.next_scan(op[, value[, value2]])` → count（别名 `mem.scan_next`）：op 为 `exact`（当前值等于 value）、`changed` / `unchanged`、`increased` / `decreased`、`bigger` / `smaller`（相对 value）、`range`（value ≤ 当前 ≤ value2）。可反复多扫。
- `mem.scan_results([offset=0[, limit=100]])` → `{{address=, value=}, ...}`；`mem.scan_count()`、`mem.scan_reset()`、`mem.scan_truncated()`。
- 限制：只支持按值首扫，**不支持 unknown initial value**；无指针扫描/反汇编/谁改写。

## 已知限制与注意

- 游戏对象偏移、UFunction 布局依赖游戏版本 **1.0.2.3104**；游戏更新后可能需要重新适配。
- 灰色扫描/数值首扫是同步的，大范围可能短暂卡住渲染线程。
- `game.state()` 可能 `nil`：对局子系统扫描需要一点时间；读取前判空。
- `before_drink` 回调运行在游戏线程，`ui.*` 不可用；其它回调（drink/cups 等）在渲染线程。
- `ue.call` 的 TArray 输入/输出、Struct raw bytes、FText 临时构造有上述限制；调用未知函数前先确认签名。
- `mem.*` 和 `ue.set` 是写操作，错误地址/类型可能崩游戏；先读后写。
- `.lua` 脚本停止/重载会清理它注册的 timer/event/热键/UI；`media` 行为见「视频与音频」。
- 本项目仅用于本地单机游戏；请遵守游戏服务条款。
