-- v0.31.2 test: homography perspective screen quad + world-space 3D image.
pgst.log("QUAD3D_TEST loaded " .. tostring(pgst.version()))
local img = ui.load_image([[C:\Users\Public\PGSTMod\assets\test_banner.png]])
pgst.log("QUAD3D_TEST image=" .. tostring(img))
if not img then return end
local logged3d = false

pgst.on_draw(function()
  ui.window("quad3d_test", "##quad3d_test", function()
    -- Screen-space trapezoid: default AddImageQuad would be two affine triangles.
    -- draw_image_quad subdivides a square->quad homography into 12x12 cells.
    ui.draw_image_quad(img, 480, 150, 920, 120, 1010, 410, 420, 440, 1, 1, 1, 0.95, 0, 0, 1, 1, 12)
    ui.draw_text(455, 105, 1, 1, 1, 1, "screen quad (homography 12x12)", 20)

    -- World-space 3D image anchored at (0,-70,140), 60x25 world units,
    -- rotated yaw=25, pitch=12, roll=-8 degrees, projected by the game camera.
    local ok = ui.draw_image_3d(img, 0, -70, 140, 60, 25, 25, 12, -8, 1, 1, 1, 0.95, 0, 0, 1, 1, 10)
    if not logged3d then
      logged3d = true
      local px, py = ui.project_world(0, -140, 141)
      pgst.log(string.format("QUAD3D_TEST draw3d_ok=%s project_center=%s,%s", tostring(ok), tostring(px), tostring(py)))
    end
    ui.draw_text(480, 115, 1, 1, 1, 1, "world 3D image: yaw25 pitch12 roll-8", 20)
  end, { x = 0, y = 0, w = 1600, h = 1000, no_titlebar = true, no_background = true,
         no_inputs = true, no_move = true, no_resize = true, no_collapse = true })
end)
