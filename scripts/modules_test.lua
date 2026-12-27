-- v0.16.0 require/module + hand_changed event self-test.
-- Rebuilds the current hand with the exact same IDs once to trigger a real hand_changed event.
local okInspect, inspect = pcall(require, "inspect")
local okJson, json = pcall(require, "dkjson")
pgst.log(string.format("modules_test require inspect=%s dkjson=%s", tostring(okInspect), tostring(okJson)))
if okInspect then pgst.log("modules_test inspect table=" .. tostring(inspect({ answer = 42, nested = { 1, 2, 3 } }):gsub("\n", " | "))) end
if okJson then pgst.log("modules_test dkjson encode=" .. tostring(json.encode({ a = 1, b = "lua" }))) end

pgst.on_event("hand_changed", function(count)
  pgst.log("modules_test EVENT hand_changed count=" .. tostring(count))
end)

local attempts = 0
local function try_trigger_hand_changed()
  attempts = attempts + 1
  local rows = game.hand()
  if not rows or #rows == 0 then
    -- PlayerProgressSubsystem scan can finish a second after script auto-start.
    if attempts < 30 then pgst.after(400, try_trigger_hand_changed)
    else pgst.log("modules_test hand unavailable after retries") end
    return
  end
  local ids = {}
  for i, row in ipairs(rows) do ids[i] = row.id end
  pgst.log(string.format("modules_test hand before=%d ids=%s (attempt %d)", #ids, table.concat(ids, ","), attempts))
  local n = game.hand_set(ids)
  pgst.log("modules_test hand_set same -> " .. tostring(n))
end
pgst.after(400, try_trigger_hand_changed)
