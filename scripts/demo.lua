-- PGST Mod Lua demo (safe: only changes state when you click the buttons)
local announced = false
pgst.log("demo.lua loaded, " .. _VERSION)

pgst.on_draw(function()
  if not announced then
    local sk = game.skills()
    local hand = game.hand()
    if sk and #sk > 0 and hand then
      announced = true
      local mz = mem.read(mem.base(), "u16")
      pgst.log(string.format("smoke: skills=%s hand=%s mem.MZ=%s",
        tostring(sk and #sk), tostring(hand and #hand), tostring(mz)))
    end
  end

  ui.window("pgst_lua_demo", "PGST Mod · Lua Demo", function()
    ui.text("Hello from Lua " .. _VERSION .. " inside PGST Mod")
    local y = game.you()
    if y then
      ui.text(string.format("YOU  %d / %d  (%.0f%%)", y.current, y.max, y.pct * 100))
      if ui.button("把我方当前酒量设为上限-1") then
        game.set_current("you", math.max(0, y.max - 1))
      end
    else
      ui.text("YOU 尚未扫描到")
    end
    local p = game.progress()
    if p then ui.text(string.format("等级 %d   硬币 %d", p.level, p.coins)) end
    if ui.button("写日志 ping") then pgst.log("pong from Lua UI button") end
    ui.same_line()
    if ui.button("恢复原版UI(如果隐藏了)") then pgst.set_main_visible(true) end
    ui.same_line()
    if ui.button("隐藏原版UI") then pgst.set_main_visible(false) end
  end, { x = 500, y = 120, w = 410, h = 230 })
end)
