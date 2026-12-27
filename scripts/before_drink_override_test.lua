-- v0.28.0 write-before dynamic Lua override test.
pgst.log("before_drink_override_test loaded " .. tostring(pgst.version()))

pgst.on_event("before_drink", function(side, value)
  local nv
  if side == 0 then nv = 7 else nv = 9 end
  pgst.log(string.format("OVERRIDE BEFORE side=%s value=%s -> %s", tostring(side), tostring(value), tostring(nv)))
  -- ui.* must be rejected inside a game-thread before_drink callback.
  local ok, err = pcall(function() ui.text("should not draw") end)
  pgst.log("OVERRIDE UI_GUARD ok=" .. tostring(ok) .. " err=" .. tostring(err))
  return nv
end)

pgst.on_event("drink", function(side, current)
  pgst.log(string.format("OVERRIDE AFTER drink side=%s current=%s", tostring(side), tostring(current)))
end)
