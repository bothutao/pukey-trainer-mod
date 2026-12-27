-- 3D 图片变换交互演示（需要 PGST Mod v0.31.2+）
-- 控制窗口里可调图片、世界位置/尺寸、yaw/pitch/roll、透明度、细分和自动旋转。
pgst.log("T3D_DEMO loaded version=" .. tostring(pgst.version()))

local imagePath = [[C:\Users\Public\PGSTMod\assets\test_banner.png]]
local img = nil
local yaw, pitch, roll = 25.0, 12.0, -8.0
local posX, posY, posZ = 0.0, -70.0, 140.0
local sizeW, sizeH = 60.0, 25.0
local alpha = 0.95
local subdiv = 10
local autoSpin = true
local spinSpeed = 35.0
local lastNow = pgst.now()
local visible = false

local function loadImage(path)
  local ok, id = pcall(ui.load_image, path)
  if ok and id then
    img = id
    pgst.log("T3D_DEMO loaded image path=" .. tostring(path) .. " id=" .. tostring(id))
  else
    pgst.log("T3D_DEMO load image failed path=" .. tostring(path) .. " err=" .. tostring(id))
  end
end
loadImage(imagePath)

local function clamp(v, a, b) if v < a then return a elseif v > b then return b end return v end

pgst.on_draw(function()
  local now = pgst.now()
  local dt = math.min(0.1, math.max(0.0, (now - lastNow) / 1000.0))
  lastNow = now
  if autoSpin then
    yaw = yaw + spinSpeed * dt
    if yaw > 180 then yaw = yaw - 360 elseif yaw < -180 then yaw = yaw + 360 end
  end

  -- 全屏透明画布：draw_image_3d 直接把图片贴到世界空间并透视投影。
  ui.window("t3d_canvas", "##t3d_canvas", function()
    if img then
      visible = ui.draw_image_3d(img, posX, posY, posZ, sizeW, sizeH,
                                 yaw, pitch, roll, 1, 1, 1, alpha, 0, 0, 1, 1, subdiv)
      -- 在图片中心画一个小十字，方便看到世界锚点。
      local px, py = ui.project_world(posX, posY, posZ)
      if px then
        ui.draw_line(px - 8, py, px + 8, py, 1, 0.9, 0.2, 0.9, 1.5)
        ui.draw_line(px, py - 8, px, py + 8, 1, 0.9, 0.2, 0.9, 1.5)
      end
    end
  end, { x = 0, y = 0, w = 1600, h = 1000, no_titlebar = true, no_background = true,
         no_inputs = true, no_move = true, no_resize = true, no_collapse = true })

  -- 控制面板放在右边，不遮住左边的 Mod 主窗口。
  ui.window("t3d_controls", "3D 图片变换演示", function()
    ui.text("v0.31.2 · 透视 homography 细分")
    ui.separator()
    local newPath = ui.input_text("图片路径", imagePath)
    if newPath ~= imagePath then imagePath = newPath end
    if ui.button("加载路径", 100) then loadImage(imagePath) end
    ui.same_line()
    if ui.button("恢复测试图", 100) then
      imagePath = [[C:\Users\Public\PGSTMod\assets\test_banner.png]]
      loadImage(imagePath)
    end
    if ui.button("重置变换", 100) then
      yaw, pitch, roll = 25, 12, -8
      posX, posY, posZ = 0, -70, 140
      sizeW, sizeH = 60, 25
      alpha, subdiv = 0.95, 10
    end
    ui.separator()
    yaw = ui.slider_float("Yaw", yaw, -180, 180)
    pitch = ui.slider_float("Pitch", pitch, -85, 85)
    roll = ui.slider_float("Roll", roll, -180, 180)
    posX = ui.slider_float("世界 X", posX, -150, 150)
    posY = ui.slider_float("世界 Y", posY, -220, -10)
    posZ = ui.slider_float("世界 Z", posZ, 20, 220)
    sizeW = ui.slider_float("世界 宽", sizeW, 5, 200)
    sizeH = ui.slider_float("世界 高", sizeH, 5, 150)
    alpha = ui.slider_float("透明度", alpha, 0.05, 1.0)
    subdiv = ui.slider_int("细分(每边小格数)", subdiv, 1, 24)
    autoSpin = ui.checkbox("自动旋转", autoSpin)
    if autoSpin then spinSpeed = ui.slider_float("转速(度/秒)", spinSpeed, -180, 180) end
    ui.separator()
    ui.text("可见=" .. tostring(visible) .. " | 图片 id=" .. tostring(img))
    ui.text("细分越高中途越平滑；Yaw/Pitch/Roll 是世界空间旋转。")
  end, { x = 985, y = 100, w = 360, h = 610 })
end)
