-- v0.20.0 additional widgets + DrawList primitives test.
local S = {
  sel = 1, radio = 2, di = 25, df = 0.35,
  col = { 0.25, 0.65, 1.0, 0.90 },
  inner = false, disable = false,
}
pgst.log("widgets_test loaded, " .. pgst.version())

pgst.on_draw(function()
  ui.window("pgst_widgets_test", "PGST Widgets / DrawList Extras", function()
    ui.text("selectable:")
    if ui.selectable("Selectable A", S.sel == 1) then S.sel = 1; pgst.log("widgets_test selectable=1") end
    ui.same_line()
    if ui.selectable("Selectable B", S.sel == 2) then S.sel = 2; pgst.log("widgets_test selectable=2") end
    ui.same_line()
    if ui.selectable("Selectable C", S.sel == 3) then S.sel = 3; pgst.log("widgets_test selectable=3") end
    ui.same_line(); ui.text("selected=" .. S.sel)

    ui.text("radio_button:")
    for i = 1, 3 do
      if ui.radio_button("Mode " .. i, S.radio == i) then
        S.radio = i
        pgst.log("widgets_test radio=" .. i)
      end
      if i < 3 then ui.same_line() end
    end

    ui.text("slider_int (track + grab) / drag_float (number box):")
    local di = ui.slider_int("Int##widgets_di", S.di, 0, 100)
    if di ~= S.di then S.di = di; pgst.log("widgets_test slider_int=" .. di) end
    ui.same_line()
    ui.text("value=" .. S.di)
    local df = ui.drag_float("Float##widgets_df", S.df, 0.01, 0.0, 1.0)
    if math.abs(df - S.df) > 1e-6 then S.df = df; pgst.log(string.format("widgets_test drag_float=%.3f", df)) end
    ui.same_line()
    ui.text(string.format("value=%.2f", S.df))

    local r, g, b, a, changed = ui.color_edit("Color##widgets_col", S.col[1], S.col[2], S.col[3], S.col[4])
    if changed then
      S.col = { r, g, b, a }
      pgst.log(string.format("widgets_test color %.2f %.2f %.2f %.2f", r, g, b, a))
    end

    ui.child("WidgetsChild", 260, 92, function()
      ui.text("ui.child scrollable area")
      local v = ui.checkbox("Child checkbox", S.inner)
      if v ~= S.inner then S.inner = v; pgst.log("widgets_test child_checkbox=" .. tostring(v)) end
      if ui.button("Child button") then pgst.log("widgets_test child_button clicked") end
    end, true)
    ui.same_line()
    ui.disabled(S.disable, function()
      if ui.button("Disabled test button") then
        if S.disable then pgst.log("widgets_test disabled_button clicked (unexpected BUG)")
        else pgst.log("widgets_test disabled_button clicked (enabled, expected)") end
      end
    end)
    local dis = ui.checkbox("Disable the test button above", S.disable)
    if dis ~= S.disable then S.disable = dis; pgst.log("widgets_test disabled=" .. tostring(dis)) end

    ui.push_id("groupA", function()
      if ui.button("Dup button") then pgst.log("widgets_test push_id groupA clicked") end
    end)
    ui.same_line()
    ui.push_id("groupB", function()
      if ui.button("Dup button") then pgst.log("widgets_test push_id groupB clicked") end
    end)
    ui.same_line()
    ui.push_id(999, function()
      if ui.button("Dup button") then pgst.log("widgets_test push_id 999 clicked") end
    end)

    local clicked = ui.button("Hover / click probe##probe")
    local hov = ui.is_item_hovered()
    local active = ui.is_item_active()
    local clickedNow = ui.is_item_clicked()
    -- ui.button() reports the release; ui.is_item_clicked() reports the press.
    -- Pressing one button therefore logs twice on purpose in this test.
    if clicked then pgst.log("widgets_test probe button clicked (release)") end
    if clickedNow then pgst.log("widgets_test probe is_item_clicked (press)") end
    ui.same_line()
    ui.text(string.format("hovered=%s active=%s", tostring(hov), tostring(active)))

    ui.collapsing_header("DrawList extras (triangle / polyline / clip)", function()
      local x, y = ui.cursor_screen_pos()
      ui.draw_triangle_filled(x + 24, y + 45, x + 45, y + 6, x + 70, y + 45, 1.0, 0.35, 0.65, 1.0)
      ui.draw_triangle(x + 90, y + 6, x + 130, y + 45, x + 82, y + 52, 0.45, 0.95, 1.0, 1.0, 2.0)
      ui.draw_polyline({ {x + 150, y + 12}, {x + 185, y + 42}, {x + 220, y + 8}, {x + 255, y + 42} }, 1.0, 0.82, 0.30, 1.0, 2.0, false)
      ui.draw_polyline({ {x + 280, y + 8}, {x + 318, y + 8}, {x + 318, y + 46}, {x + 280, y + 46} }, 0.45, 1.0, 0.70, 1.0, 2.0, true)
      -- Separate second row for clipping so it does not cover the shapes above.
      local cy = y + 72
      ui.with_clip_rect(x, cy, x + 150, cy + 48, function()
        ui.draw_rect_gradient(x, cy, x + 320, cy + 46, 0.22, 0.55, 1.0, 1.0, 0.55, 0.25, 0.90, 1.0)
        ui.draw_text(x + 8, cy + 8, 1, 1, 1, 1, "CLIPPED at x+150 — this text continues but is hidden", 16)
        ui.draw_circle_filled(x + 125, cy + 34, 17, 1.0, 0.9, 0.35, 1.0)
      end, false)
      ui.draw_text(x + 158, cy + 12, 0.72, 0.92, 1.0, 1.0, "← clip cuts here (rest hidden)", 16)
      ui.dummy(420, 128)
    end, true)

    -- Keep the tree last: collapsing/expanding changes how many Lua widgets follow.
    ui.tree("Tree node (last; starts open)", function()
      ui.text("tree child: callbacks and TreePop are safe")
    end, true)
  end, { x = 520, y = 86, w = 500, h = 590 })
end)
