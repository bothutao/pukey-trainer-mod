-- v0.24.0 extra events: progress_changed, mouse_moved, mouse_wheel.
local lastMoveLog = 0

pgst.on_event("mouse_moved", function(x, y)
  local now = pgst.now()
  if now - lastMoveLog >= 150 then
    lastMoveLog = now
    pgst.log(string.format("events2_test mouse_moved x=%s y=%s", tostring(x), tostring(y)))
  end
end)
pgst.on_event("mouse_wheel", function(delta)
  pgst.log("events2_test mouse_wheel delta=" .. tostring(delta))
end)
pgst.on_event("progress_changed", function()
  local p = game.progress()
  if p then pgst.log(string.format("events2_test progress_changed level=%d xp=%d coins=%d", p.level or -1, p.xp or -1, p.coins or -1)) end
end)

pgst.log("events2_test loaded " .. tostring(pgst.version()))

-- Deterministic progress_changed trigger: coins +1, wait, then restore.
-- PlayerProgressSubsystem scan can finish after script start, so retry until available.
local triggerAttempts = 0
local function triggerProgressTest()
  triggerAttempts = triggerAttempts + 1
  local p = game.progress()
  if not p then
    if triggerAttempts < 30 then pgst.after(500, triggerProgressTest)
    else pgst.log("events2_test FAIL: game.progress nil after retries") end
    return
  end
  local original = p.coins
  pgst.log(string.format("events2_test trigger attempt=%d: coins %s -> %s", triggerAttempts, tostring(original), tostring(original + 1)))
  local ok = game.set_progress("coins", original + 1)
  pgst.log("events2_test game.set_progress(coins,+1) -> " .. tostring(ok))
  pgst.after(700, function()
    local back = game.set_progress("coins", original)
    pgst.log(string.format("events2_test restored coins -> %s (original=%s)", tostring(back), tostring(original)))
  end)
end
pgst.after(500, triggerProgressTest)
