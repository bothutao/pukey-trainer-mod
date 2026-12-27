-- v0.29.0 follow-up: proper ue.call return capture for GetCurrentRoundNumber and
-- GetCurrentGameLevelData once BCS_MainGameSubsystem has been discovered.
pgst.log("round_state_test2 loaded " .. tostring(pgst.version()))

local function fmtState(s)
  if not s then return "nil" end
  return string.format("phase=%s turn=%s in_game=%s cheer=%s event=%s gauge=%s sub=%s",
    tostring(s.phase), tostring(s.turn), tostring(s.in_game), tostring(s.first_cheer_done),
    tostring(s.event_scene), tostring(s.fam_rule_gauge), string.format("%X", s.subsystem or 0))
end

local doneOnce = false
local function tryGetters(tag)
  local s = game.state()
  if not s then pgst.log("ROUND_STATE2 " .. tag .. " state=nil"); return end
  pgst.log("ROUND_STATE2 " .. tag .. " " .. fmtState(s))
  if doneOnce then return end
  doneOnce = true
  -- pcall returns: true, <ue.call results: ok, ret, outs>
  local p1, ok1, ret1, outs1 = pcall(ue.call, s.subsystem, "GetCurrentRoundNumber")
  pgst.log(string.format("ROUND_STATE2 getter GetCurrentRoundNumber pcall=%s ok=%s ret=%s type=%s outs_type=%s",
    tostring(p1), tostring(ok1), tostring(ret1), type(ret1), type(outs1)))
  local p2, ok2, ret2, outs2 = pcall(ue.call, s.subsystem, "GetCurrentGameLevelData")
  pgst.log(string.format("ROUND_STATE2 getter GetCurrentGameLevelData pcall=%s ok=%s ret=%s type=%s outs_type=%s",
    tostring(p2), tostring(ok2), tostring(ret2), type(ret2), type(outs2)))
  if type(ret2) == "number" and ret2 ~= 0 then
    pgst.log(string.format("ROUND_STATE2 leveldata name=%s cls=%s", tostring(ue.name(ret2)), tostring(ue.class_name(ret2))))
  end
end

pgst.after(1000, function() tryGetters("t1") end)
pgst.every(2000, function() tryGetters("tick") end)
pgst.on_event("round_state_changed", function() pgst.log("ROUND_STATE2 change " .. fmtState(game.state())) end)
