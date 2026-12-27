-- v0.23.1 safe diagnostics: FName lookup, ue.props.type, ue.get(name/ftext), TArray regression.
-- Does NOT call any NameProperty-taking game function yet (the earlier "None" attempt SEH'd).
local function run()
  local pp = nil
  for _, o in ipairs(ue.find("PlayerProgressSubsystem", nil, 16)) do
    if ue.class_name(o) == "BCS_PlayerProgressSubsystem" then pp = o end
  end
  pgst.log("name_text_test loaded " .. tostring(pgst.version()) .. " pp=" .. tostring(pp and string.format("%X", pp) or "nil"))
  if not pp then return end

  local fi, fn = ue.fname("None")
  pgst.log(string.format("name_text_test ue.fname('None') -> id=%s number=%s", tostring(fi), tostring(fn)))

  local props = ue.props(pp)
  local arrayCount, textCount = 0, 0
  for _, p in ipairs(props) do
    if p.type == "ArrayProperty" then arrayCount = arrayCount + 1 end
    if p.type == "TextProperty" then textCount = textCount + 1 end
    if p.name == "CurrentSkillItems" or p.name == "UnlockedSkillItems" or p.name == "CurrentPlayerLevel" or p.name == "SkillItemRanks" then
      pgst.log(string.format("name_text_test prop %s type=%s size=%d", p.name, tostring(p.type), p.size))
    end
  end
  pgst.log(string.format("name_text_test props=%d arrays=%d texts=%d", #props, arrayCount, textCount))

  -- Regression: TArray return + Out params must still work.
  local okIds, ids = ue.call(pp, "GetCurrentSkillItemIDs")
  local okXp, retXp, outsXp = ue.call(pp, "GetXPProgressInCurrentLevel")
  pgst.log(string.format("name_text_test regression ids=%s xpOK=%s xpCurrent=%s xpRequired=%s",
    type(ids) == "table" and #ids or tostring(ids), tostring(okXp),
    tostring(outsXp and outsXp.OutCurrent), tostring(outsXp and outsXp.OutRequired)))

  -- Find a real drink data asset (from glasses, else GObjects) and inspect its NameProperty values.
  local drinkObj, drinkSource = nil, "none"
  local cups = game.glasses()
  if type(cups) == "table" then
    for _, c in ipairs(cups) do
      if type(c.drink_data) == "number" and c.drink_data > 0x10000 then drinkObj = c.drink_data; drinkSource = "glasses" break end
    end
  end
  if not drinkObj then
    for _, o in ipairs(ue.find(nil, "BCS_DrinkDataAsset", 32)) do
      local nm = tostring(ue.name(o))
      if ue.class_name(o) == "BCS_DrinkDataAsset" and nm:sub(1, 9) ~= "Default__" then drinkObj = o; drinkSource = "find"; break end
    end
  end
  if drinkObj then
    pgst.log(string.format("name_text_test drinkObj=%s source=%s class=%s name=%s", string.format("%X", drinkObj), drinkSource, tostring(ue.class_name(drinkObj)), tostring(ue.name(drinkObj))))
    local nameProps, textProps = 0, 0
    for _, p in ipairs(ue.props(drinkObj)) do
      if p.type == "NameProperty" then
        nameProps = nameProps + 1
        local okN, nm = pcall(ue.get, drinkObj, p.name, "name")
        pgst.log(string.format("name_text_test NameProp %s -> pcall=%s value=%s", p.name, tostring(okN), tostring(nm)))
      elseif p.type == "TextProperty" then
        textProps = textProps + 1
        if textProps <= 4 then
          local okT, txt = pcall(ue.get, drinkObj, p.name, "ftext")
          pgst.log(string.format("name_text_test TextProp %s -> pcall=%s value=%s", p.name, tostring(okT), tostring(txt and tostring(txt):gsub("\n", " | ") or "nil")))
        end
      end
    end
    pgst.log(string.format("name_text_test drinkProps=%d names=%d texts=%d", #ue.props(drinkObj), nameProps, textProps))
  else
    pgst.log("name_text_test no BCS_DrinkDataAsset found")
  end

  -- Safe FName round-trip through UE's standard string library (no game-state logic).
  local klib = nil
  local kfound = ue.find("KismetStringLibrary", nil, 32)
  for _, o in ipairs(kfound) do
    if ue.class_name(o) == "KismetStringLibrary" then klib = o; break end
  end
  pgst.log(string.format("name_text_test KismetStringLibrary find=%d cdo=%s", #kfound, tostring(klib and string.format("%X", klib) or "nil")))
  if klib then
    local okN2S, n2s = ue.call(klib, "Conv_NameToString", { "None" })
    pgst.log(string.format("name_text_test Conv_NameToString('None' NameProperty) ok=%s result=%s", tostring(okN2S), tostring(n2s)))
    local okS2N, s2n = ue.call(klib, "Conv_StringToName", { "DA_Drink_0010" })
    pgst.log(string.format("name_text_test Conv_StringToName('DA_Drink_0010' FString) ok=%s result=%s", tostring(okS2N), tostring(s2n)))
    if type(s2n) == "string" then
      local okBack, back = ue.call(klib, "Conv_NameToString", { s2n })
      pgst.log(string.format("name_text_test roundtrip NameToString(NameToString(Name)) ok=%s equal=%s result=%s", tostring(okBack), tostring(back == "DA_Drink_0010"), tostring(back)))
    end
  end

  -- Hand asset FText fallback check.
  local hand = game.hand()
  if type(hand) == "table" and #hand > 0 then
    local asset = hand[1].asset
    pgst.log(string.format("name_text_test hand1 id=%s asset=%s", tostring(hand[1].id), tostring(asset)))
    if type(asset) == "number" and asset > 0x10000 then
      local found = false
      for _, p in ipairs(ue.props(asset)) do
        if p.type == "TextProperty" then
          found = true
          local okT, txt = pcall(ue.get, asset, p.name, "ftext")
          pgst.log(string.format("name_text_test handFText %s -> pcall=%s value=%s", p.name, tostring(okT), tostring(txt and tostring(txt):gsub("\n", " | ") or "nil")))
          break
        end
      end
      if not found then pgst.log("name_text_test no TextProperty on hand[1].asset") end
    end
  else
    pgst.log("name_text_test hand array unavailable")
  end
end

pgst.log("ue_name_text_test.lua loaded, " .. _VERSION)
pgst.after(1800, run)
