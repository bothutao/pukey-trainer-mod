-- v0.21.0 input.* keyboard/mouse send + listen self-test.
-- All sending actions are explicitly triggered by a real key press or a button click.
local function mouse_pos_string()
  local x, y = input.mouse_pos()
  return tostring(x) .. "," .. tostring(y)
end

pgst.log(string.format("input_test loaded %s foreground=%s mouse=%s",
  tostring(pgst.version()), tostring(input.is_foreground()), mouse_pos_string()))

-- F6: send F9 down now, release after 180ms via pgst.after (tests key_down/key_up + on_key listener).
pgst.on_key(0x75, function()
  local ok = input.key_down(0x78)
  pgst.log("input_test F6: input.key_down(F9) -> " .. tostring(ok))
  pgst.after(180, function()
    local up = input.key_up(0x78)
    pgst.log("input_test input.key_up(F9) -> " .. tostring(up) .. " pos=" .. mouse_pos_string())
  end)
end)
pgst.on_key(0x78, function()
  pgst.log("input_test LISTEN F9 from synthetic key_down/key_up")
end)

-- F8: key_tap F10 with a 100ms hold (pending release handled in HookedPresent).
pgst.on_key(0x77, function()
  local ok = input.key_tap(0x79, 100)
  pgst.log("input_test F8: input.key_tap(F10,100) -> " .. tostring(ok))
end)
pgst.on_key(0x79, function()
  pgst.log("input_test LISTEN F10 from key_tap")
end)

-- F7: move mouse by +40/+20 then restore after 600ms.
pgst.on_key(0x76, function()
  local x, y = input.mouse_pos()
  pgst.log(string.format("input_test F7: before mouse=%s,%s", tostring(x), tostring(y)))
  local ok = input.mouse_move(x + 40, y + 20)
  pgst.log("input_test input.mouse_move(x+40,y+20) -> " .. tostring(ok))
  pgst.after(600, function()
    local restored = input.mouse_move(x, y)
    pgst.log("input_test mouse_move restored -> " .. tostring(restored) .. " pos=" .. mouse_pos_string())
  end)
end)

-- F5: synthetic left click at the current cursor position. Hover the button below first.
pgst.on_key(0x74, function()
  local ok = input.mouse_click(1, 80)
  pgst.log("input_test F5: input.mouse_click(1,80) -> " .. tostring(ok))
end)

input.on_mouse(1, function(vk) pgst.log("input_test LISTEN on_mouse left vk=" .. tostring(vk)) end)
input.on_mouse(2, function(vk) pgst.log("input_test LISTEN on_mouse right vk=" .. tostring(vk)) end)

pgst.on_draw(function()
  ui.window("pgst_input_test", "PGST Input API Test", function()
    ui.text("foreground=" .. tostring(input.is_foreground()) .. "  cursor=" .. mouse_pos_string())
    ui.text("F6: key_down(F9) -> wait 180ms -> key_up")
    ui.text("F8: key_tap(F10, 100ms)")
    ui.text("F7: mouse_move(+40,+20), restore after 600ms")
    ui.text("F5: mouse_click(left) at current cursor")
    if ui.button("mouse_click target: hover here, then press F5", 360) then
      pgst.log("input_test BUTTON remained: input.mouse_click clicked this button")
    end
    local l = input.is_mouse_down(1) and "down" or "up"
    local r = input.is_mouse_down(2) and "down" or "up"
    ui.text("is_mouse_down: left=" .. l .. " right=" .. r)
  end, { x = 540, y = 86, w = 500, h = 250 })
end)
