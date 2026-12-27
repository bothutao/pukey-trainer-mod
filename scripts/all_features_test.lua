-- PGST Mod Lua 全功能测试面板（v0.31.5，含锁定位置点击测试）
-- 非破坏性为主：不自动写酒量、不自动发键盘、不自动播视频。
pgst.log("ALLTEST loaded version=" .. tostring(pgst.version()))

local S = {
  tick = 0, tab = "overview", clicks = 0, checks = true, list = 1, combo = 1,
  name = "测试输入", multi = "多行文本\n第二行\n中文 OK",
  yaw = 25, pitch = 12, roll = -8, alpha = 0.95, subdiv = 10,
  video = nil, videoTried = false, memNote = "", memAddr = nil,
  ueNote = "", lastLog = "", absHits = 0, absTargetX = 0, absTargetY = 0,
  absScreenX = 0, absScreenY = 0,
  lockX = 1060, lockY = 672, lockHits = 0,
  lockBtnClientX = 0, lockBtnClientY = 0, lockBtnScreenX = 0, lockBtnScreenY = 0,
}

local function log(msg) pgst.log("ALLTEST " .. tostring(msg)) end
local function try(tag, fn, ...)
  local ok, r = pcall(fn, ...)
  if not ok then log(tag .. " FAIL " .. tostring(r)) end
  return ok, r
end
local function hexaddr(a) return string.format("0x%X", a) end

-- resources
local banner, gif, memtex, font
do
  local ok, r = pcall(ui.load_image, [[C:\Users\Public\PGSTMod\assets\test_banner.png]])
  if ok then banner = r end
  ok, r = pcall(ui.load_gif, [[C:\Users\Public\PGSTMod\assets\ui_test.gif]])
  if ok then gif = r end
  local pixels = {}
  for y = 0, 15 do
    for x = 0, 15 do
      local on = ((x + y) % 2) == 0
      pixels[#pixels + 1] = string.char(on and 235 or 40, on and 95 or 55, on and 170 or 140, 255)
    end
  end
  ok, r = pcall(ui.create_texture, 16, 16, table.concat(pixels))
  if ok then memtex = r end
  ok, r = pcall(ui.load_font, [[C:\Windows\Fonts\msyh.ttc]], 18, false, "测试字形ABC")
  if ok then font = r end
  log(string.format("resources banner=%s gif=%s memtex=%s font=%s", tostring(banner), tostring(gif), tostring(memtex), tostring(font)))
  pcall(ui.style_var, "WindowRounding", 6)
  pcall(ui.style_var, "FramePadding", 6, 4)
end

-- load (not play) the low-res mp4 once
pgst.after(600, function()
  if S.videoTried then return end
  S.videoTried = true
  local ok, id = pcall(ui.load_video, [[C:\Users\Public\PGSTMod\sample-10s-360p.mp4]])
  S.video = ok and id or nil
  log("load_video ok=" .. tostring(ok) .. " id=" .. tostring(id))
end)

-- ---------------- tabs ----------------
local function readout(label, obj)
  if type(obj) ~= "table" then ui.text(label .. " = " .. tostring(obj)); return end
  local parts = {}
  for _, k in ipairs({ "current", "previous", "max", "pct", "is_busted" }) do
    if obj[k] ~= nil then parts[#parts + 1] = k .. "=" .. tostring(obj[k]) end
  end
  ui.text(label .. ": " .. table.concat(parts, "  "))
end

local function tab_overview()
  S.tab = "overview"
  ui.text("PGST Mod Lua " .. tostring(pgst.version()) .. "  |  " .. tostring(pgst.now()))
  ui.text("pid=" .. tostring(mem.pid()) .. " mem.base=" .. hexaddr(mem.base()) .. " self=" .. hexaddr(mem.self()))
  local st = game.state()
  if st then
    ui.text(string.format("state: phase=%s turn=%s in_game=%s cheer=%s event=%s gauge=%s",
      tostring(st.phase), tostring(st.turn), tostring(st.in_game), tostring(st.first_cheer_done),
      tostring(st.event_scene), tostring(st.fam_rule_gauge)))
  else
    ui.text("game.state() = nil")
  end
  readout("YOU", game.you())
  readout("FEMME", game.femme())
  local pr = game.progress()
  if pr then
    ui.text(string.format("progress: level=%s xp=%s max=%s coins=%s hand=%s",
      tostring(pr.level), tostring(pr.xp), tostring(pr.alcohol_max), tostring(pr.coins), tostring(pr.initial_hand)))
  end
  local gs = game.glasses()
  ui.text("game.glasses() count=" .. tostring(#gs) .. "  (A8 过滤后的活动三只)")
  if ui.table("alltest_glasses", { "slot", "glass", "alcohol", "final", "result", "opened" }, function()
    ui.table_headers_row()
    for _, g in ipairs(gs) do
      ui.table_next_row()
      ui.table_set_column(0); ui.text(tostring(g.slot))
      ui.table_set_column(1); ui.text(hexaddr(g.glass))
      ui.table_set_column(2); ui.text(tostring(g.alcohol))
      ui.table_set_column(3); ui.text(tostring(g.final_alcohol))
      ui.table_set_column(4); ui.text(tostring(g.result_alcohol))
      ui.table_set_column(5); ui.text(tostring(g.opened))
    end
  end, { borders = true, row_bg = true }) then end
  if ui.button("写一条测试日志") then
    S.clicks = S.clicks + 1
    log("manual log click=" .. tostring(S.clicks))
  end
end

local function tab_controls()
  S.tab = "controls"
  if ui.button("点击计数 " .. tostring(S.clicks)) then
    S.clicks = S.clicks + 1
    log("button clicked n=" .. tostring(S.clicks))
  end
  if ui.button("悬停看 tooltip", 120) then log("tooltip button clicked") end
  if ui.is_item_hovered and ui.is_item_hovered() then ui.tooltip("tooltip 正常") end
  S.checks = ui.checkbox("复选框", S.checks)
  S.name = ui.input_text("单行输入", S.name)
  ui.text("长度=" .. tostring(#S.name))
  ui.text("多行输入")
  S.multi = ui.input_text_multiline("多行", S.multi, -1, 66)
  local items = { "列表项 A", "列表项 B", "列表项 C", "列表项 D" }
  local newList = ui.listbox("ListBox", S.list, items, 4)
  if newList ~= S.list then S.list = newList; log("listbox -> " .. tostring(newList)) end
  local combos = { "选项 1", "选项 2", "选项 3" }
  S.combo = ui.combo("Combo", S.combo, combos)
  ui.progress(0.42, "progress 42%")
  ui.separator()
  if ui.button("打开 Popup") then ui.open_popup("alltest_popup") end
  if ui.popup("alltest_popup", function()
    ui.text("Popup 内容：点击下面关闭")
    if ui.button("关闭 Popup") then ui.close_current_popup(); log("popup closed") end
  end) then end
  if ui.button("打开 Modal") then ui.open_modal("全功能 Modal") end
  if ui.modal("全功能 Modal", function()
    ui.text("Modal 内容")
    if ui.button("关闭 Modal") then ui.close_modal("全功能 Modal"); log("modal closed") end
  end) then end
  ui.separator()
  if ui.button("相对鼠标 +20,+10") then
    log("input.mouse_move_relative -> " .. tostring(input.mouse_move_relative(20, 10)))
  end
  ui.text("input.is_foreground=" .. tostring(input.is_foreground()))
  ui.separator()
  ui.text("绝对鼠标测试：下面按钮就是目标位置。")
  ui.text("点『绝对移动并自动左键』后，会 SetCursorPos 到目标按钮中心并 mouse_click(1,80)。")
  local tx, ty = ui.cursor_screen_pos()
  local _, textH = ui.text_size("目标按钮")
  S.absTargetX = tx + 150
  S.absTargetY = ty + textH * 0.5 + 4  -- button height = textH + 2*FramePadding.y (FramePadding.y=4)
  -- ImGui coords are relative to the game client area; mouse_move uses SYSTEM screen coords.
  local sx, sy = ui.client_to_screen(S.absTargetX, S.absTargetY)
  S.absScreenX = sx or S.absTargetX
  S.absScreenY = sy or S.absTargetY
  if ui.button("【目标按钮】绝对鼠标命中 " .. tostring(S.absHits) .. " 次", 300) then
    S.absHits = S.absHits + 1
    log("ABSMOUSE target clicked hits=" .. tostring(S.absHits))
  end
  ui.text(string.format("目标中心 ImGui(客户区)=%.1f, %.1f  →  系统屏幕=%.1f, %.1f",
    S.absTargetX, S.absTargetY, S.absScreenX, S.absScreenY))
  if ui.button("绝对鼠标：移动到目标并自动左键", 300) then
    local mx, my = S.absScreenX, S.absScreenY
    local moved = input.mouse_move(mx, my)
    log(string.format("ABSMOUSE move_to(screen)=%.1f,%.1f (client %.1f,%.1f) ok=%s",
      mx, my, S.absTargetX, S.absTargetY, tostring(moved)))
    if moved then
      pgst.after(160, function()
        local clicked = input.mouse_click(1, 80)
        log("ABSMOUSE mouse_click(1,80)=" .. tostring(clicked))
      end)
    end
  end
end

local function tab_tables_plots()
  S.tab = "plots"
  ui.text("自动列名 Table")
  ui.table("alltest_table_auto", { "名称", "数值", "备注" }, function()
    ui.table_headers_row()
    for i = 1, 5 do
      ui.table_next_row()
      ui.table_set_column(0); ui.text("行 " .. i)
      ui.table_set_column(1); ui.text(tostring(i * 11))
      ui.table_set_column(2); ui.text(i % 2 == 0 and "偶" or "奇")
    end
  end, { borders = true, row_bg = true, resizable = true })
  ui.spacing()
  ui.text("手动列 TableSetupColumn（固定 130 + Stretch）")
  ui.table("alltest_table_manual", 2, function()
    ui.table_setup_column("键", 130)
    ui.table_setup_column("值", -1)
    ui.table_headers_row()
    for i = 1, 3 do
      ui.table_next_row()
      ui.table_next_column(); ui.text("key_" .. i)
      ui.table_next_column(); ui.text("value_" .. i)
    end
  end, { borders = true, row_bg = true })
  local data = {}
  local base = S.tick * 0.08
  for i = 1, 32 do data[i] = math.sin(base + i * 0.3) * 0.5 + 0.5 end
  ui.plot_lines("PlotLines 正弦波", data, { h = 65, overlay = "lines", color = { 0.3, 0.9, 0.7, 1 } })
  ui.plot_histogram("PlotHistogram", data, { h = 65, overlay = "hist", color = { 1.0, 0.55, 0.25, 1 } })
end

local function tab_images()
  S.tab = "images"
  ui.text(string.format("banner=%s gif=%s memtex=%s", tostring(banner), tostring(gif), tostring(memtex)))
  if banner then
    local w, h = ui.image_size(banner)
    ui.text(string.format("test_banner.png  %dx%d", w, h))
    ui.image(banner, 260, 108)
    ui.separator()
    ui.text("draw_image_uv 中心裁剪")
    local x, y = ui.cursor_screen_pos()
    ui.draw_image_uv(banner, x, y, 240, 100, 0.15, 0.1, 0.85, 0.9)
    ui.dummy(240, 100)
    ui.text("draw_image_sliced 九宫格")
    x, y = ui.cursor_screen_pos()
    ui.draw_image_sliced(banner, x, y, 260, 80, 28, 28, 24, 24)
    ui.dummy(260, 80)
  end
  if memtex then
    ui.text("create_texture 内存 checker")
    ui.image(memtex, 64, 64)
    ui.same_line()
  end
  if gif then
    ui.text("load_gif 动画 " .. tostring(ui.gif_frame_count(gif)) .. " 帧")
    ui.image(gif, 64, 64)
  end
  ui.separator()
  if font then
    ui.with_font(font, 22, function() ui.text("自定义 Glyph: 测试字形 ABC 123") end)
  else
    ui.text("load_font 失败（检查 msyh.ttc）")
  end
end

local function tab_3d()
  S.tab = "3d"
  ui.text("ui.draw_image_quad / ui.draw_image_3d / ui.project_world")
  S.yaw = ui.slider_float("Yaw", S.yaw, -180, 180)
  S.pitch = ui.slider_float("Pitch", S.pitch, -85, 85)
  S.roll = ui.slider_float("Roll", S.roll, -180, 180)
  S.alpha = ui.slider_float("Alpha", S.alpha, 0.05, 1)
  S.subdiv = ui.slider_int("Subdiv", S.subdiv, 1, 24)
  if banner then
    -- Screen-space homography preview inside this window (clipped to window).
    local x, y = ui.cursor_screen_pos()
    ui.draw_image_quad(banner, x + 20, y + 10, x + 310, y, x + 350, y + 150, x, y + 170,
      1, 1, 1, S.alpha, 0, 0, 1, 1, S.subdiv)
    ui.dummy(360, 180)
    ui.text("全屏 3D 世界预览正在另外的画布上绘制（本 Tab 激活时）")
  end
  local px, py = ui.project_world(0, -140, 141)
  ui.text("project_world(0,-140,141) = " .. tostring(px) .. "," .. tostring(py))
end

local function tab_media()
  S.tab = "media"
  local id = S.video
  if not id then
    ui.text("视频未加载")
    if ui.button("重新加载 sample-10s-360p.mp4") then
      local ok, v = pcall(ui.load_video, [[C:\Users\Public\PGSTMod\sample-10s-360p.mp4]])
      S.video = ok and v or nil
      log("load_video retry ok=" .. tostring(ok) .. " id=" .. tostring(v))
    end
    return
  end
  local w, h = ui.video_size(id)
  local dur = ui.video_duration(id)
  ui.text(string.format("video id=%s  %sx%s  dur=%.2fs  playing=%s paused=%s  time=%.2f",
    tostring(id), tostring(w), tostring(h), dur or -1,
    tostring(ui.video_is_playing(id)), tostring(ui.video_is_paused(id)), ui.video_time(id)))
  if ui.button("播放") then ui.video_play(id) end
  ui.same_line()
  if ui.button("暂停") then ui.video_pause(id) end
  ui.same_line()
  if ui.button("继续") then ui.video_resume(id) end
  ui.same_line()
  if ui.button("停止") then ui.video_stop(id) end
  local lv = S.loop == nil and true or S.loop
  local nl = ui.checkbox("循环", lv)
  if nl ~= lv then S.loop = nl; ui.video_set_loop(id, nl) end
  ui.video_image(id, 480, math.floor(480 * h / w + 0.5))
end

local function tab_memue()
  S.tab = "memue"
  ui.text("mem / ue 反射")
  ui.text("mem.base=" .. hexaddr(mem.base()) .. " self=" .. hexaddr(mem.self()) .. " pid=" .. tostring(mem.pid()))
  ui.text("AOB 主模块扫描: mem.scan('4D 8B ?? 48 89 5C 24', 3) 可调用")
  if ui.button("内存读写/扫描自测 (首扫约3s)") then
    local a = S.memAddr
    if not a then a = mem.alloc(64); S.memAddr = a end
    local marker = 7654321
    mem.write(a, "i32", marker)
    local n1 = mem.first_scan("i32", marker, { limit = 200000 })
    mem.write(a, "i32", marker + 1)
    local n2 = mem.next_scan("changed")
    local n3 = mem.next_scan("exact", marker + 1)
    local results = mem.scan_results(0, 5)
    S.memNote = string.format("marker addr=%s first=%s changed=%s exact=%s truncated=%s results[1]=%s",
      hexaddr(a), tostring(n1), tostring(n2), tostring(n3), tostring(mem.scan_truncated()),
      results[1] and hexaddr(results[1].address) or "nil")
    log("mem test: " .. S.memNote)
  end
  if S.memNote ~= "" then ui.text(S.memNote) end
  ui.separator()
  if ui.button("UE find / props / call 探测") then
    -- There can be many UFunction objects whose names contain PlayerController;
    -- 20 hits misses the actual BP_PlayerController_MainGame_C instance.
    local list = ue.find("PlayerController", nil, 200)
    local pc = nil
    for _, o in ipairs(list) do
      local cn = ue.class_name(o)
      local nm = ue.name(o)
      if type(cn) == "string" and cn == "BP_PlayerController_MainGame_C" and not tostring(nm):find("^Default__") then pc = o; break end
    end
    S.ueNote = "ue.find(PlayerController)=" .. tostring(#list) .. " pc=" .. tostring(pc and hexaddr(pc) or "nil")
    log(S.ueNote)
    if pc then
      local props = ue.props(pc)
      local fns = ue.functions(pc)
      local ok, ret, outs = pcall(ue.call, pc, "GetPlayerViewPoint")
      S.ueNote = S.ueNote .. string.format(" props=%d fns=%d call_ok=%s", #props, #fns, tostring(ok))
      log("ue props/fns/call: " .. S.ueNote)
    end
  end
  if S.ueNote ~= "" then ui.text(S.ueNote) end
end

local function tab_lockclick()
  S.tab = "lockclick"
  ui.text("锁定位置窗口点击测试")
  ui.text("主 Lua 滑条改 X/Y：锁定窗口用 lock_pos=true 每帧跟随，no_move/no_resize 拖动不了。")
  ui.text("点主 Lua 按钮后，绝对鼠标会点到锁定窗口里的目标按钮。")
  S.lockX = ui.slider_float("锁定窗口 X", S.lockX, 500, 1060)
  S.lockY = ui.slider_float("锁定窗口 Y", S.lockY, 480, 690)
  ui.text(string.format("锁定窗口位置 = (%.1f, %.1f)  尺寸 300x78  不可拖动/不可缩放", S.lockX, S.lockY))
  ui.text(string.format("目标按钮中心 客户区=(%.1f, %.1f) → 系统屏幕=(%.1f, %.1f)",
    S.lockBtnClientX, S.lockBtnClientY, S.lockBtnScreenX, S.lockBtnScreenY))
  ui.text("锁定窗口内目标按钮被点中次数 = " .. tostring(S.lockHits))
  if ui.button("绝对鼠标：点锁定窗口里的目标按钮", 340) then
    local mx, my = S.lockBtnScreenX, S.lockBtnScreenY
    local moved = input.mouse_move(mx, my)
    log(string.format("LOCKCLICK move_to(screen)=%.1f,%.1f ok=%s", mx, my, tostring(moved)))
    if moved then
      pgst.after(160, function()
        log("LOCKCLICK mouse_click=" .. tostring(input.mouse_click(1, 80)))
      end)
    end
  end
end

-- ---------------- main ----------------
pgst.on_draw(function()
  S.tick = S.tick + 1
  ui.window("allfeat", "PGST Mod · 全功能测试 v0.31.5", function()
    ui.menu_bar(function()
      ui.menu("文件", function()
        if ui.menu_item("测试菜单项：计数 +1") then S.clicks = S.clicks + 1; log("menu item click=" .. tostring(S.clicks)) end
      end, true)
      ui.menu("帮助", function()
        ui.menu_item("PGST Mod Lua 全功能测试面板", true, false)
      end, true)
    end)
    ui.text("非破坏性测试面板：不自动写酒量 / 不自动发键盘 / 不自动播放视频")
    ui.text("资源: banner=" .. tostring(banner) .. " gif=" .. tostring(gif) .. " memtex=" .. tostring(memtex) .. " font=" .. tostring(font))
    ui.tab_bar("allfeat_tabs", function()
      ui.tab_item("总览", tab_overview)
      ui.tab_item("控件", tab_controls)
      ui.tab_item("锁定点击", tab_lockclick)
      ui.tab_item("表格/图表", tab_tables_plots)
      ui.tab_item("图片/字体", tab_images)
      ui.tab_item("3D", tab_3d)
      ui.tab_item("音视频", tab_media)
      ui.tab_item("内存/UE", tab_memue)
    end)
  end, { x = 400, y = 60, w = 820, h = 600, menu_bar = true })

  -- 主 Lua 生成的“不可移动”测试窗口：lock_pos=true 让主 Lua 每帧用 x/y 强制定位。
  ui.window("allfeat_lock_target", "锁定点击目标", function()
    local tx, ty = ui.cursor_screen_pos()
    local _, th = ui.text_size("锁定窗口目标")
    S.lockBtnClientX = tx + 140
    S.lockBtnClientY = ty + th * 0.5 + 4
    local sx, sy = ui.client_to_screen(S.lockBtnClientX, S.lockBtnClientY)
    S.lockBtnScreenX = sx or S.lockBtnClientX
    S.lockBtnScreenY = sy or S.lockBtnClientY
    if ui.button("锁定窗口目标：命中 " .. tostring(S.lockHits) .. " 次", 280) then
      S.lockHits = S.lockHits + 1
      log("LOCKCLICK target clicked hits=" .. tostring(S.lockHits))
    end
  end, { x = S.lockX, y = S.lockY, w = 300, h = 78, no_move = true, no_resize = true,
         no_collapse = true, lock_pos = true })

  if S.tab == "3d" and banner then
    ui.window("allfeat_canvas", "##allfeat_canvas", function()
      ui.draw_image_3d(banner, 0, -70, 140, 45, 19, S.yaw, S.pitch, S.roll,
        1, 1, 1, S.alpha, 0, 0, 1, 1, S.subdiv)
    end, { x = 0, y = 0, w = 1600, h = 1000, no_titlebar = true, no_background = true,
           no_inputs = true, no_move = true, no_resize = true, no_collapse = true })
  end
end)
