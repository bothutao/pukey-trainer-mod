-- PGST Mod Lua v0.12 test: DrawList + style + timers. Safe: display-only + logs.
local ticks = 0
local every_id
pgst.log("draw_demo.lua loaded, " .. _VERSION)
every_id = pgst.every(500, function()
  ticks = ticks + 1
  pgst.log("draw_demo timer tick " .. ticks)
  if ticks >= 3 then
    local ok = pgst.cancel(every_id)
    pgst.log("draw_demo timer canceled=" .. tostring(ok))
  end
end)
pgst.after(800, function() pgst.log("draw_demo after 800ms fired") end)

pgst.on_draw(function()
  ui.window("pgst_draw_demo", "PGST DrawList + Timer Test", function()
    -- Correct pattern: draw the custom background first, reserve its height with
    -- ui.dummy(), then let normal ImGui widgets continue below it.
    local x, y = ui.cursor_screen_pos()
    local w, h = ui.available_size()
    ui.draw_rect_gradient(x, y, x + w, y + 66, 0.25, 0.55, 1.0, 0.95, 0.10, 0.25, 0.55, 0.95)
    ui.draw_rect(x, y, x + w, y + 66, 0.60, 0.85, 1.0, 1.0, 2, 8)
    ui.draw_text(x + 14, y + 8, 1.0, 1.0, 1.0, 1.0, "Hello DrawList! 中文也正常", 20)
    ui.draw_text(x + 14, y + 36, 0.78, 0.90, 1.0, 1.0, "先画背景 → dummy → 普通控件", 14)
    ui.draw_circle_filled(x + w - 30, y + 33, 9, 1.0, 0.40, 0.80, 1.0)
    ui.draw_line(x + 10, y + 66, x + w - 10, y + 66, 0.30, 0.65, 1.0, 1.0, 2)
    ui.dummy(w, 70)
    ui.text("DrawList 卡片已用 cursor_screen_pos 对齐，不再重叠")
    ui.text(string.format("timer ticks: %d", ticks))
    local tw, th = ui.text_size("DrawList text", 16)
    ui.text(string.format("text_size = %.1f x %.1f", tw, th))
    if ui.button("写日志 ping (DrawList)") then
      pgst.log("draw_demo button clicked, ticks=" .. ticks)
    end
  end, { x = 500, y = 120, w = 420, h = 230 })
end)
