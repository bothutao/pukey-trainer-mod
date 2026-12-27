-- v0.25.0 type-aware ue.get self-test.
local attempts = 0
local function run()
  attempts = attempts + 1
  local pp = nil
  for _, o in ipairs(ue.find("PlayerProgressSubsystem", nil, 16)) do
    if ue.class_name(o) == "BCS_PlayerProgressSubsystem" then pp = o end
  end
  if not pp then pgst.log("ue_get_test FAIL: no pp"); return end
  pgst.log("ue_get_test loaded " .. tostring(pgst.version()) .. " pp=" .. string.format("%X", pp))

  local lvl = ue.get(pp, "CurrentPlayerLevel")
  local lvlHint = ue.get(pp, "CurrentPlayerLevel", "u32")
  pgst.log(string.format("ue_get_test CurrentPlayerLevel auto=%s (%s) explicitU32=%s", tostring(lvl), type(lvl), tostring(lvlHint)))

  local items = ue.get(pp, "CurrentSkillItems")
  if type(items) == "table" then
    local names = {}
    for i = 1, math.min(#items, 5) do names[#names + 1] = tostring(ue.name(items[i])) end
    pgst.log(string.format("ue_get_test CurrentSkillItems type=table n=%d first=%s", #items, names[1]))
  else
    pgst.log("ue_get_test CurrentSkillItems type=" .. type(items) .. " value=" .. tostring(items))
  end
  local unlocked = ue.get(pp, "UnlockedSkillItems")
  pgst.log(string.format("ue_get_test UnlockedSkillItems type=%s n=%s", type(unlocked), type(unlocked) == "table" and #unlocked or tostring(unlocked)))
  local ranks = ue.get(pp, "SkillItemRanks")
  pgst.log(string.format("ue_get_test SkillItemRanks(type map) -> %s len=%s", type(ranks), type(ranks) == "string" and #ranks or tostring(ranks)))

  -- Wait until hand/progress scan is ready, then get FText with no explicit type using property-type dispatch.
  pgst.after(1200, function()
    local hand = game.hand()
    if type(hand) == "table" and #hand > 0 and type(hand[1].asset) == "number" then
      local asset = hand[1].asset
      local okT, txt = pcall(ue.get, asset, "ItemName")
      pgst.log(string.format("ue_get_test auto FText ItemName -> pcall=%s type=%s value=%s", tostring(okT), type(txt), tostring(txt and tostring(txt):gsub("\n", " | ") or "nil")))
      local okN, nm = pcall(ue.get, asset, "Name")
      pgst.log(string.format("ue_get_test asset.Name maybe -> pcall=%s value=%s", tostring(okN), tostring(nm)))
    else
      pgst.log("ue_get_test hand not ready, skip FText auto get")
    end
    pgst.log("ue_get_test done")
  end)
end
pgst.log("ue_get_test.lua loaded, " .. _VERSION)
pgst.after(500, run)
