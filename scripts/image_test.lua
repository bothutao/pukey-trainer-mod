-- v0.18.0 image/texture test. Load once, not inside on_draw.
local dir = pgst.scripts_dir()
if dir:sub(-1) ~= "\\" and dir:sub(-1) ~= "/" then dir = dir .. "\\" end
local path = dir .. "assets\\test_banner.png"
local img = ui.load_image(path)
pgst.log("image_test load=" .. tostring(img ~= nil) .. " id=" .. tostring(img) .. " path=" .. path)
local missing = ui.load_image(dir .. "assets\\no_such_file.png")
pgst.log("image_test missing_is_nil=" .. tostring(missing == nil))
if img == nil then
  pgst.log("image_test FAIL: image not loaded")
  return
end
local img2 = ui.load_image(path)
pgst.log("image_test cache_same_id=" .. tostring(img == img2))
local iw, ih = ui.image_size(img)
pgst.log(string.format("image_test size=%dx%d version=%s", iw, ih, tostring(pgst.version())))
local bold = ui.load_font("C:\\Windows\\Fonts\\msyhbd.ttc", 20, true)

pgst.on_draw(function()
  ui.window("pgst_image_test", "PGST Lua Images / Texture", function()
    ui.text(string.format("image id=%d  source=%dx%d", img, iw, ih))
    -- DrawList image behind, rounded corners; reserve the same height for layout.
    local x, y = ui.cursor_screen_pos()
    local cw = ui.available_size()
    local ch = cw * ih / iw
    ui.draw_image(img, x, y, cw, ch, 1, 1, 1, 1, 16)
    ui.dummy(cw, ch)
    ui.text("↑ ui.draw_image(): rounded corners, scaled to available width")
    -- Normal ImGui image item, native 480x200 (may be clipped if window narrower).
    ui.image(img)
    ui.text("↑ ui.image(): normal layout item (native size)")
    if bold then
      ui.with_font(bold, 22, function()
        if ui.image_button(img, 190, 79) then
          pgst.log("image_test image_button clicked")
        end
      end)
    end
    ui.same_line()
    ui.text("← ui.image_button()")
    ui.text("tinted draw_image (w=150,h=62, alpha=0.85):")
    local tx, ty = ui.cursor_screen_pos()
    ui.draw_image(img, tx, ty, 150, 62, 1.0, 0.65, 0.80, 0.85, 10)
    ui.dummy(150, 62)
  end, { x = 430, y = 86, w = 540, h = 660 })
end)
