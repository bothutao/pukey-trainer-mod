-- v0.29.0 round/phase state API + events test.
pgst.log("round_state_test loaded " .. tostring(pgst.version()))

local lastKey = ""

local function fmtState(s)
  if not s then return "nil" end
  return string.format("phase=%s turn=%s in_game=%s cheer=%s event=%s gauge=%s sub=%s",
    tostring(s.phase), tostring(s.turn), tostring(s.in_game), tostring(s.first_cheer_done),
    tostring(s.event_scene), tostring(s.fam_rule_gauge), string.format("%X", s.subsystem or 0))
end

local function poll(tag)
  local s = game.state()
  local key = fmtState(s)
  if key ~= lastKey then
    lastKey = key
    pgst.log("ROUND_STATE poll " .. tag .. " " .. key)
  end
end

pgst.after(1500, function()
  local s = game.state()
  pgst.log("ROUND_STATE init " .. fmtState(s))
  if s and s.subsystem and s.subsystem ~= 0 then
    local ok, callok, ret, outs = pcall(ue.call, s.subsystem, "GetCurrentRoundNumber")
    pgst.log(string.format("ROUND_STATE getter GetCurrentRoundNumber pcall=%s callok=%s ret=%s (%s) outs=%s",
      tostring(ok), tostring(callok), tostring(ret), type(ret), type(outs)))
    ok, callok, ret, outs = pcall(ue.call, s.subsystem, "GetCurrentGameLevelData")
    pgst.log(string.format("ROUND_STATE getter GetCurrentGameLevelData pcall=%s callok=%s ret=%s (%s) outs=%s",
      tostring(ok), tostring(callok), tostring(ret), type(ret), type(outs)))
  end
end)
pgst.every(400, function() poll("tick") end)

pgst.on_event("round_state_changed", function()
  pgst.log("ROUND_STATE EVENT round_state_changed " .. fmtState(game.state()))
end)
pgst.on_event("phase_changed", function(oldv, newv)
  pgst.log(string.format("ROUND_STATE EVENT phase_changed old=%s new=%s state=%s", tostring(oldv), tostring(newv), fmtState(game.state())))
end)
pgst.on_event("turn_changed", function(oldv, newv)
  pgst.log(string.format("ROUND_STATE EVENT turn_changed old=%s new=%s state=%s", tostring(oldv), tostring(newv), fmtState(game.state())))
end)
pgst.on_event("game_phase_changed", function(oldv, newv)
  pgst.log(string.format("ROUND_STATE EVENT game_phase_changed old=%s new=%s", tostring(oldv), tostring(newv)))
end)
pgst.on_event("first_cheer_changed", function(oldv, newv)
  pgst.log(string.format("ROUND_STATE EVENT first_cheer_changed old=%s new=%s", tostring(oldv), tostring(newv)))
end)
pgst.on_event("event_scene_changed", function(oldv, newv)
  pgst.log(string.format("ROUND_STATE EVENT event_scene_changed old=%s new=%s", tostring(oldv), tostring(newv)))
end)
pgst.on_event("fam_rule_gauge_changed", function(oldv, newv)
  pgst.log(string.format("ROUND_STATE EVENT fam_rule_gauge_changed old=%s new=%s", tostring(oldv), tostring(newv)))
end)
