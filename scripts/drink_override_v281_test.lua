-- v0.28.1 before_drink/drink_before edge-case acceptance.
-- step 1: single callback returns 41 -> written should be 41 (also covers a first-sighting opponent)
-- step 2: both return nil -> written should stay original
-- step 3: A returns value+1, B (registered as legacy "drink_before") returns value+2 -> written original+3
-- step 4: A raises an error -> caught, A removed, B still runs, written stays original
-- step 5: A is gone, B still runs without error
local step = 0

pgst.log("drink_override_v281_test loaded " .. tostring(pgst.version()))

pgst.on_event("before_drink", function(side, value)
  step = step + 1
  pgst.log(string.format("V281 A #%d side=%s in=%s", step, tostring(side), tostring(value)))
  if step == 1 then return 41 end
  if step == 2 then return nil end
  if step == 3 then return value + 1 end
  if step == 4 then error("V281 deliberate callback error") end
  return nil
end)

pgst.on_event("drink_before", function(side, value)
  pgst.log(string.format("V281 B step=%s side=%s in=%s", tostring(step), tostring(side), tostring(value)))
  if step == 3 then return value + 2 end
  return nil
end)

pgst.on_event("drink", function(side, current)
  pgst.log(string.format("V281 AFTER step=%s side=%s current=%s", tostring(step), tostring(side), tostring(current)))
end)
