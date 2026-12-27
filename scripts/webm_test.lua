-- v0.30.4 test: WEBM playback + pause/resume + video_time + relative mouse button.
pgst.log("WEBM_TEST start version=" .. tostring(pgst.version()))

local webm_id = nil

pgst.after(800, function()
  local ok, id = pcall(ui.load_video, [[C:\Users\Public\PGSTMod\sample-10s-360p.webm]])
  pgst.log("WEBM_TEST load_video pcall=" .. tostring(ok) .. " id=" .. tostring(id))
  if not ok or not id then return end
  webm_id = id
  local w, h = ui.video_size(id)
  local dur = ui.video_duration(id)
  pgst.log(string.format("WEBM_TEST size=%sx%s dur=%.2f time=%s", tostring(w), tostring(h), dur,
    tostring(ui.video_time(id))))
  local pok, pv = pcall(ui.video_play, id)
  pgst.log("WEBM_TEST play pcall=" .. tostring(pok) .. " ret=" .. tostring(pv))

  -- Auto verify pause freezes video_time; resume advances it again.
  pgst.after(2500, function()
    local t0 = ui.video_time(id)
    local p = ui.video_pause(id)
    pgst.log(string.format("VCTRL pause=%s is_paused=%s time=%.3f playing=%s",
      tostring(p), tostring(ui.video_is_paused(id)), t0, tostring(ui.video_is_playing(id))))
    pgst.after(1200, function()
      local t1 = ui.video_time(id)
      pgst.log(string.format("VCTRL paused+1.2s time=%.3f delta=%.3f is_paused=%s playing=%s",
        t1, t1 - t0, tostring(ui.video_is_paused(id)), tostring(ui.video_is_playing(id))))
      local r = ui.video_resume(id)
      pgst.log(string.format("VCTRL resume=%s is_paused=%s playing=%s",
        tostring(r), tostring(ui.video_is_paused(id)), tostring(ui.video_is_playing(id))))
      pgst.after(1200, function()
        local t2 = ui.video_time(id)
        pgst.log(string.format("VCTRL resumed+1.2s time=%.3f delta_from_pause=%.3f playing=%s",
          t2, t2 - t0, tostring(ui.video_is_playing(id))))
      end)
    end)
  end)
end)

pgst.on_draw(function()
  if not webm_id then return end
  ui.window("webm_test", "WEBM Test", function()
    ui.text("WEBM playing=" .. tostring(ui.video_is_playing(webm_id)) ..
            " paused=" .. tostring(ui.video_is_paused(webm_id)))
    ui.text(string.format("time=%.2f / %.2f", ui.video_time(webm_id), ui.video_duration(webm_id)))
    if ui.button("暂停") then
      pgst.log("VCTRL UI pause=" .. tostring(ui.video_pause(webm_id)))
    end
    ui.same_line()
    if ui.button("继续") then
      pgst.log("VCTRL UI resume=" .. tostring(ui.video_resume(webm_id)))
    end
    ui.same_line()
    if ui.button("相对鼠标 +20,+10") then
      pgst.log("VCTRL UI mouse_move_relative=" .. tostring(input.mouse_move_relative(20, 10)))
    end
    ui.video_image(webm_id, 600, 338)
  end, { x = 480, y = 130, w = 650, h = 450 })
end)
