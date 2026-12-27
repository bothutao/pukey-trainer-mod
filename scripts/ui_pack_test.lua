-- v0.30.0 UI pack + Media Foundation video/audio test.
pgst.log("ui_pack_test loaded " .. tostring(pgst.version()))

local state = {
  clicks = 0,
  menu_hits = 0,
  checked = true,
  list = 1,
  multi = "多行输入测试\n第二行 abc 123",
  loop = true,
  tick = 0,
  closed_popup = 0,
  closed_modal = 0,
}

local function try(name, fn, ...)
  local ok, a, b = pcall(fn, ...)
  pgst.log(string.format("UI_TEST load %s ok=%s a=%s b=%s", name, tostring(ok), tostring(a), tostring(b)))
  if ok then return a, b end
  return nil
end

local banner = try("load_image", ui.load_image, [[C:\Users\Public\PGSTMod\assets\test_banner.png]])
local gif = try("load_gif", ui.load_gif, [[C:\Users\Public\PGSTMod\assets\ui_test.gif]])
local memtex = nil
do
  local t = {}
  for y = 0, 7 do
    for x = 0, 7 do
      if ((x + y) % 2) == 0 then t[#t + 1] = string.char(255, 90, 120, 255)
      else t[#t + 1] = string.char(30, 30, 40, 255) end
    end
  end
  memtex = try("create_texture", ui.create_texture, 8, 8, table.concat(t))
end

local custom_font = nil
do
  local ok, font = pcall(ui.load_font, [[C:\Windows\Fonts\msyh.ttc]], 18, false, "自定义字形ABC")
  pgst.log("UI_TEST custom_font ok=" .. tostring(ok) .. " font=" .. tostring(font))
  if ok then custom_font = font end
  ui.style_var("ItemSpacing", { x = 6, y = 6 })
  ui.style_var("FramePadding", 6, 4)
  pgst.log("UI_TEST style_var vector ItemSpacing={6,6} FramePadding=(6,4)")
end

local video = nil
local VIDEO_PATH = [[C:\Users\Public\PGSTMod\sample-10s-360p.mp4]]
pgst.after(600, function()
  local ok, id = pcall(ui.load_video, VIDEO_PATH)
  pgst.log("UI_TEST load_video ok=" .. tostring(ok) .. " id=" .. tostring(id))
  if ok and id then
    video = id
    local w, h = ui.video_size(id)
    local dur = ui.video_duration(id)
    pgst.log(string.format("UI_TEST video size=%sx%s dur=%.2f playing=%s", tostring(w), tostring(h), dur, tostring(ui.video_is_playing(id))))
    local pok, pv = pcall(ui.video_play, id)
    pgst.log("UI_TEST autoplay ok=" .. tostring(pok) .. " play=" .. tostring(pv))
  end
end)

local function tab_controls()
  ui.text("标准控件 + 新控件")
  if ui.button("按钮点击 +1 [" .. tostring(state.clicks) .. "]") then
    state.clicks = state.clicks + 1
    pgst.log("UI_TEST button clicked n=" .. tostring(state.clicks))
  end
  state.checked = ui.checkbox("复选框测试", state.checked)
  ui.text("复选=" .. tostring(state.checked))

  ui.separator()
  ui.text("ListBox (index=" .. tostring(state.list) .. ")")
  local newsel = ui.listbox("测试列表", state.list, { "选项 A", "选项 B", "选项 C" }, 3)
  if newsel ~= state.list then
    state.list = newsel
    pgst.log("UI_TEST listbox changed -> " .. tostring(newsel))
  end

  ui.separator()
  ui.text("InputTextMultiline")
  state.multi = ui.input_text_multiline("多行文本", state.multi, -1, 70)
  ui.text("当前长度=" .. tostring(#state.multi))

  ui.separator()
  if ui.button("打开 Popup") then ui.open_popup("ui_pack_popup") end
  if ui.popup("ui_pack_popup", function()
    ui.text("这是 Popup 的内容")
    if ui.button("关闭 Popup") then
      state.closed_popup = state.closed_popup + 1
      pgst.log("UI_TEST popup closed n=" .. tostring(state.closed_popup))
      ui.close_current_popup()
    end
  end) then
    -- popup currently visible
  end

  if ui.button("打开 Modal") then ui.open_modal("UI Pack Modal") end
  local modal_visible = ui.modal("UI Pack Modal", function()
    ui.text("这是 Modal 的内容（模态遮挡）")
    if ui.button("关闭 Modal") then
      state.closed_modal = state.closed_modal + 1
      pgst.log("UI_TEST modal closed n=" .. tostring(state.closed_modal))
      ui.close_modal("UI Pack Modal")
    end
  end)
  if modal_visible then ui.text("Modal 已显示") end
end

local table_logged = false
local function tab_tables()
  ui.text("自动列名的 Table")
  ui.table("uipack_tbl_auto", { "名称", "数值", "备注" }, function()
    if not table_logged then
      table_logged = true
      pgst.log("UI_TEST table_column_count=" .. tostring(ui.table_column_count()))
    end
    ui.table_headers_row()
    for i = 1, 4 do
      ui.table_next_row()
      ui.table_set_column(0); ui.text("行 " .. i)
      ui.table_set_column(1); ui.text(tostring(i * 11))
      ui.table_set_column(2); ui.text(i % 2 == 0 and "偶" or "奇")
    end
  end, { borders = true, row_bg = true, resizable = true })

  ui.spacing()
  ui.text("手动 TableSetupColumn（固定宽度 + Stretch）")
  ui.table("uipack_tbl_manual", 2, function()
    ui.table_setup_column("键", 140)
    ui.table_setup_column("值", -1)
    ui.table_headers_row()
    for i = 1, 3 do
      ui.table_next_row()
      ui.table_next_column(); ui.text("key_" .. i)
      ui.table_next_column(); ui.text("value_" .. i)
    end
  end, { borders = true, row_bg = true })
end

local function tab_plots()
  local data = {}
  local base = state.tick * 0.08
  for i = 1, 32 do data[i] = math.sin(base + i * 0.3) * 0.5 + 0.5 end
  ui.text("PlotLines / PlotHistogram")
  ui.plot_lines("正弦波", data, { h = 70, overlay = "lines", color = { 0.3, 0.9, 0.7, 1 } })
  ui.plot_histogram("直方图", data, { h = 70, overlay = "hist", color = { 1.0, 0.55, 0.25, 1 } })
end

local function tab_images()
  ui.text(string.format("banner=%s gif=%s memtex=%s", tostring(banner), tostring(gif), tostring(memtex)))
  if banner then
    local w, h = ui.image_size(banner)
    ui.text(string.format("banner %dx%d", w, h))
    ui.image(banner, 260, 108)
    ui.separator()
    ui.text("draw_image_uv（中心 50%% 裁剪）")
    local cx, cy = ui.cursor_screen_pos()
    ui.dummy(260, 85)
    ui.draw_image_uv(banner, cx, cy, 260, 85, 0.25, 0.25, 0.75, 0.75, 1, 1, 1, 1, 8)
    ui.separator()
    ui.text("draw_image_sliced（九宫格 border=28）")
    cx, cy = ui.cursor_screen_pos()
    ui.dummy(260, 95)
    ui.draw_image_sliced(banner, cx, cy, 260, 95, 28, 28, 28, 28)
  end
  ui.separator()
  if memtex then
    ui.text("create_texture 内存纹理（8x8 棋盘格）：")
    ui.image(memtex, 48, 48)
  end
  if gif then
    local n = ui.gif_frame_count(gif)
    local gw, gh = ui.image_size(gif)
    ui.text(string.format("GIF 动画 %dx%d frames=%d", gw, gh, n))
    ui.image(gif, 64, 64)
  end
  if custom_font then
    ui.separator()
    ui.with_font(custom_font, 0, function()
      ui.text("自定义 Glyph 范围：自定义字形 ABC 0123")
    end)
  end
end

local function tab_video()
  if not video then
    ui.text("视频尚未加载（或加载失败）")
    if ui.button("重试加载视频") then
      local ok, id = pcall(ui.load_video, VIDEO_PATH)
      pgst.log("UI_TEST load_video retry ok=" .. tostring(ok) .. " id=" .. tostring(id))
      if ok and id then video = id end
    end
    return
  end
  local w, h = ui.video_size(video)
  local dur = ui.video_duration(video)
  ui.text(string.format("视频 %dx%d 时长 %.1fs 播放中=%s 循环=%s",
    w, h, dur, tostring(ui.video_is_playing(video)), tostring(state.loop)))
  if ui.button("播放视频（从头+声音）") then
    pgst.log("UI_TEST video_play=" .. tostring(ui.video_play(video)))
  end
  ui.same_line()
  if ui.button("停止视频") then
    ui.video_stop(video)
    pgst.log("UI_TEST video_stop")
  end
  ui.same_line()
  if ui.button("切换循环") then
    state.loop = not state.loop
    ui.video_set_loop(video, state.loop)
    pgst.log("UI_TEST video loop=" .. tostring(state.loop))
  end
  ui.same_line()
  if ui.button("加载1080p 测试.mp4（可能卡）") then
    local ok, id = pcall(ui.load_video, [[C:\Users\Public\PGSTMod\测试.mp4]])
    pgst.log("UI_TEST load 1080p ok=" .. tostring(ok) .. " id=" .. tostring(id))
    if ok and id then video = id; ui.video_play(id) end
  end
  ui.separator()
  local vw = 600
  ui.video_image(video, vw, math.floor(vw * h / w + 0.5))
end

pgst.on_draw(function()
  state.tick = state.tick + 1
  if not state.show then state.show = true end
  ui.window("ui_pack_test", "UI Pack Test v0.30", function()
    ui.menu_bar(function()
      ui.menu("文件", function()
        if ui.menu_item("菜单项：计数 +1") then
          state.menu_hits = state.menu_hits + 1
          pgst.log("UI_TEST menu_item hit=" .. tostring(state.menu_hits))
        end
      end, true)
      ui.menu("帮助", function()
        ui.menu_item("这是一个 MenuItem", true, true)
      end, true)
    end)
    ui.text("v0.30.0 UI pack 测试窗口")
    ui.tab_bar("ui_pack_tabs", function()
      ui.tab_item("视频", tab_video)
      ui.tab_item("控件", tab_controls)
      ui.tab_item("表格", tab_tables)
      ui.tab_item("图表", tab_plots)
      ui.tab_item("图片/字体", tab_images)
    end)
  end, { x = 440, y = 70, w = 770, h = 600, menu_bar = true })
end)
