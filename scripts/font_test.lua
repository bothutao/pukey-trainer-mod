-- v0.17.0 custom font test (Microsoft YaHei Bold, installed with Windows).
-- Load font once, not inside on_draw.
pgst.log("font_test.lua loaded, " .. _VERSION)
local bold = ui.load_font("C:\\Windows\\Fonts\\msyhbd.ttc", 20.0, true)
pgst.log("font_test bold_load=" .. tostring(bold ~= nil) .. " handle=" .. tostring(bold))
local beforeDefault = ui.current_font()

pgst.on_draw(function()
  ui.window("pgst_font_test", "Font Test 字体测试", function()
    ui.text("默认字体：Hello 中文字体 123")
    if bold then
      ui.with_font(bold, 26.0, function()
        ui.text("微软雅黑 Bold 26：Keep Going  酒诡 Lv.MAX")
        ui.text("这是通过 Lua 动态加载的字体")
      end)
      ui.with_font(bold, 0.0, function()
        ui.text("with_font(bold, 0)：保持当前字号")
      end)
      if ui.button("用 Bold 20 显示按钮") then pgst.log("font_test button clicked") end
    else
      ui.text("font load failed")
    end
    ui.text("sans default font again")
  end, { x = 500, y = 120, w = 500, h = 230 })
end)
