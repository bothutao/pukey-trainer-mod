-- v0.22.0 ue.call complex parameter self-test (read-only except a harmless HasAllSkillItems check).
local pp = nil
for _, o in ipairs(ue.find("PlayerProgressSubsystem", nil, 16)) do
  if ue.class_name(o) == "BCS_PlayerProgressSubsystem" then pp = o end
end
pgst.log("ue_complex_test loaded " .. tostring(pgst.version()) .. " pp=" .. tostring(pp and string.format("%X", pp) or "nil"))
if not pp then pgst.log("ue_complex_test FAIL: no pp"); return end

local function short_name(addr)
  local n = ue.name(addr) or "?"
  return (n:match("[^/\\]+$") or n)
end
local function show_array(label, t)
  if type(t) ~= "table" then pgst.log(label .. " type=" .. type(t) .. " value=" .. tostring(t)); return end
  local vals = {}
  for i = 1, math.min(#t, 20) do vals[#vals + 1] = tostring(t[i]) end
  pgst.log(string.format("%s type=table n=%d vals=[%s]", label, #t, table.concat(vals, ",")))
end

-- TArray<int32> ReturnValue (FString/struct reading is type-aware now).
local okIds, ids = ue.call(pp, "GetCurrentSkillItemIDs")
pgst.log(string.format("ue_complex_test GetCurrentSkillItemIDs ok=%s retType=%s", tostring(okIds), type(ids)))
show_array("ue_complex_test ids", ids)

-- TArray<UObject*> ReturnValue.
local okItems, items = ue.call(pp, "GetCurrentSkillItems")
pgst.log(string.format("ue_complex_test GetCurrentSkillItems ok=%s retType=%s", tostring(okItems), type(items)))
if type(items) == "table" then
  local names = {}
  for i = 1, math.min(#items, 8) do names[#names + 1] = short_name(items[i]) end
  pgst.log(string.format("ue_complex_test itemCount=%d firstNames=[%s]", #items, table.concat(names, ",")))
else
  pgst.log("ue_complex_test GetCurrentSkillItems FAIL type=" .. type(items))
end

-- Pure Out params (no ReturnValue): expect outs.OutCurrent / outs.OutRequired numbers.
local okXp, retXp, outsXp = ue.call(pp, "GetXPProgressInCurrentLevel")
pgst.log(string.format("ue_complex_test GetXPProgressInCurrentLevel ok=%s ret=%s outsType=%s OutCurrent=%s OutRequired=%s",
  tostring(okXp), tostring(retXp), type(outsXp),
  tostring(outsXp and outsXp.OutCurrent), tostring(outsXp and outsXp.OutRequired)))

-- TArray<UObject*> const-ref input: pass the unlocked list back into HasAllSkillItems.
local okUnlocked, unlocked = ue.call(pp, "GetUnlockedSkillItems")
pgst.log(string.format("ue_complex_test GetUnlockedSkillItems ok=%s retType=%s", tostring(okUnlocked), type(unlocked)))
if type(unlocked) == "table" then
  local names = {}
  for i = 1, math.min(#unlocked, 8) do names[#names + 1] = short_name(unlocked[i]) end
  pgst.log(string.format("ue_complex_test unlockedCount=%d firstNames=[%s]", #unlocked, table.concat(names, ",")))
  local okAll, resultAll = ue.call(pp, "HasAllSkillItems", { unlocked })
  pgst.log(string.format("ue_complex_test HasAllSkillItems(unlocked array) ok=%s result=%s", tostring(okAll), tostring(resultAll)))
  local okEmpty, resultEmpty = ue.call(pp, "HasAllSkillItems", { {} })
  pgst.log(string.format("ue_complex_test HasAllSkillItems(empty array) ok=%s result=%s", tostring(okEmpty), tostring(resultEmpty)))
else
  pgst.log("ue_complex_test unlocked array missing, skip TArray input test")
end

-- Another TArray<int32> ReturnValue: it needs a Difficulty enum input first.
local okDiff, difficulty = ue.call(pp, "GetDifficulty")
pgst.log(string.format("ue_complex_test GetDifficulty ok=%s retType=%s value=%s", tostring(okDiff), type(difficulty), tostring(difficulty)))
if type(difficulty) == "number" then
  local okTable, tableData = ue.call(pp, "GetCumulativeXPTable", { difficulty })
  pgst.log(string.format("ue_complex_test GetCumulativeXPTable(difficulty) ok=%s retType=%s", tostring(okTable), type(tableData)))
  show_array("ue_complex_test cumulativeXP", tableData)
end
