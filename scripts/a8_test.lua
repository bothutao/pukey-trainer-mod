-- Temporary quiet autoRun for the v0.31.3 A8 glass selection test.
pgst.log("A8_TEST loaded version=" .. tostring(pgst.version()))
local last = ""
local function tick()
  local gs = game.glasses()
  local parts = {}
  for i, g in ipairs(gs) do
    parts[#parts + 1] = string.format("%d:glass=%s alcohol=%d final=%d result=%d", i, tostring(g.glass), g.alcohol, g.final_alcohol, g.result_alcohol)
  end
  local s = table.concat(parts, " | ")
  if s ~= last then
    last = s
    pgst.log("A8_TEST active count=" .. tostring(#gs) .. " " .. s)
  end
end
pgst.on_draw(tick)
