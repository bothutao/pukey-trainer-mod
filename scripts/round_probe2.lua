-- v0.29.0 game round/phase state discovery probe (stage 2, read-only).
-- Focus: Chobi condition classes, custom subsystems, BP_GameMode -> GameState,
-- MainGameState ability objects (bIsActive/StateName/StatusCheckPhase).
local function chunk(tag, s, n)
  n = n or 600
  local i = 1
  while i <= #s do
    pgst.log(tag .. string.sub(s, i, i + n - 1))
    i = i + n
  end
end

local function shortVal(v)
  if type(v) == "string" then
    local s = v:gsub("\n", " ")
    if #s > 100 then s = s:sub(1, 100) .. "..." end
    return s
  elseif type(v) == "table" then
    return "<table:" .. tostring(#v) .. ">"
  end
  return tostring(v)
end

local scalarTypes = {
  BoolProperty = true, ByteProperty = true, IntProperty = true, EnumProperty = true,
  FloatProperty = true, DoubleProperty = true, ObjectProperty = true, NameProperty = true,
  Int64Property = true, WeakObjectProperty = true
}

local function propNameRelevant(name)
  local kws = {"Phase","Round","Turn","State","Shuffle","Curr","Active","Playing","Winner","Lose","Result",
               "GameOver","Flow","Step","Index","Count","Drink","Glass","Board","Rule","Status","Stage",
               "Ability","GameState","Player","Enable","Skip","Finish","End","Start","Pause"}
  for _, k in ipairs(kws) do
    if string.find(name, k, 1, true) then return true end
  end
  return false
end

local function dumpRelevantScalars(tag, o, allSmall)
  local ok, props = pcall(ue.props, o)
  if not ok then pgst.log(tag .. " props ERROR " .. tostring(props)); return end
  local small = #props <= 40
  local acc = ""
  for _, p in ipairs(props) do
    local ty = tostring(p.type)
    local nm = tostring(p.name)
    if scalarTypes[ty] and (allSmall or small or propNameRelevant(nm)) then
      local okv, v = pcall(ue.get, o, nm)
      local sv = okv and shortVal(v) or ("ERR:" .. tostring(v))
      acc = acc .. string.format("%s=%s;", nm, sv)
      if #acc > 600 then chunk(tag .. " V ", acc); acc = "" end
    end
  end
  if #acc > 0 then chunk(tag .. " V ", acc) end
end

local function findByClassPattern(pat, limit)
  local ok, arr = pcall(ue.find, nil, pat, limit)
  if not ok then pgst.log("R2 find ERROR pat=" .. tostring(pat) .. " " .. tostring(arr)); return {} end
  return arr
end

local function isDefaultName(nm)
  return string.sub(tostring(nm), 1, 9) == "Default__"
end

local function sectionChobi()
  local arr = ue.find("Chobi", nil, 512)
  pgst.log("R2 CHOBI total=" .. #arr)
  local byClass = {}
  local first = {}
  for _, o in ipairs(arr) do
    local cn = tostring(ue.class_name(o))
    local nm = tostring(ue.name(o))
    byClass[cn] = (byClass[cn] or 0) + 1
    if not first[cn] then first[cn] = { o = o, nm = nm } end
  end
  local names = {}
  for k in pairs(byClass) do names[#names + 1] = k end
  table.sort(names)
  for _, k in ipairs(names) do
    pgst.log(string.format("R2 CHOBI class=%s count=%d sample=%s", k, byClass[k], first[k].nm))
  end
  for _, k in ipairs(names) do
    local interesting = (string.find(k, "Subsystem", 1, true) or string.find(k, "Manager", 1, true) or
      string.find(k, "State", 1, true) or string.find(k, "Context", 1, true) or
      string.find(k, "Runtime", 1, true) or string.find(k, "Save", 1, true) or
      string.find(k, "Data", 1, true)) and k ~= "Function" and k ~= "Class" and k ~= "Package"
    if interesting then
      local e = first[k]
      pgst.log(string.format("R2 CHOBI DUMP class=%s obj=%X name=%s", k, e.o, e.nm))
      local okp, props = pcall(ue.props, e.o)
      if okp then
        local acc = ""
        for _, p in ipairs(props) do
          acc = acc .. string.format("%s:%s@%X;", tostring(p.name), tostring(p.type), p.offset or 0)
          if #acc > 600 then chunk("R2 CHOBI P ", acc); acc = "" end
        end
        if #acc > 0 then chunk("R2 CHOBI P ", acc) end
      end
    end
  end
end

local function sectionSubsystems()
  local arr = ue.find(nil, "Subsystem", 512)
  pgst.log("R2 SUBSYS classes total=" .. #arr)
  local byClass = {}
  local first = {}
  for _, o in ipairs(arr) do
    local cn = tostring(ue.class_name(o))
    local nm = tostring(ue.name(o))
    byClass[cn] = (byClass[cn] or 0) + 1
    if not first[cn] then first[cn] = { o = o, nm = nm } end
  end
  local names = {}
  for k in pairs(byClass) do names[#names + 1] = k end
  table.sort(names)
  for _, k in ipairs(names) do
    if string.find(k, "BCS", 1, true) or string.find(k, "Chobi", 1, true) or
       string.find(k, "Bacchus", 1, true) or string.find(k, "MainGame", 1, true) then
      pgst.log(string.format("R2 SUBSYS class=%s count=%d sample=%s", k, byClass[k], first[k].nm))
    end
  end
end

local function sectionGamePhase()
  local arr = findByClassPattern("BCS_GamePhaseSubsystem", 16)
  pgst.log("R2 GAMEPHASE objects=" .. #arr)
  for _, o in ipairs(arr) do
    local nm = tostring(ue.name(o))
    local cn = tostring(ue.class_name(o))
    pgst.log(string.format("R2 GAMEPHASE obj=%X name=%s cls=%s", o, nm, cn))
    if not isDefaultName(nm) and cn ~= "Class" then
      dumpRelevantScalars("R2 GAMEPHASE", o, true)
    end
  end
end

local function sectionGameModeAndState()
  local arr = findByClassPattern("BP_GameMode_MainGame", 32)
  pgst.log("R2 GAMEMODE objects=" .. #arr)
  for _, gm in ipairs(arr) do
    local nm = tostring(ue.name(gm))
    local cn = tostring(ue.class_name(gm))
    pgst.log(string.format("R2 GAMEMODE obj=%X name=%s cls=%s", gm, nm, cn))
    if not isDefaultName(nm) and cn ~= "Class" then
      dumpRelevantScalars("R2 GAMEMODE", gm, false)
      local ok, gs = pcall(ue.get, gm, "GameState")
      pgst.log(string.format("R2 GAMEMODE GameState=%s (type=%s)", tostring(gs), type(gs)))
      if ok and type(gs) == "number" and gs ~= 0 then
        local gnm = tostring(ue.name(gs))
        local gcn = tostring(ue.class_name(gs))
        pgst.log(string.format("R2 GSTATE obj=%X name=%s cls=%s", gs, gnm, gcn))
        local okp, props = pcall(ue.props, gs)
        if okp then
          local acc = ""
          for _, p in ipairs(props) do
            acc = acc .. string.format("%s:%s@%X;", tostring(p.name), tostring(p.type), p.offset or 0)
            if #acc > 600 then chunk("R2 GSTATE P ", acc); acc = "" end
          end
          if #acc > 0 then chunk("R2 GSTATE P ", acc) end
        end
        dumpRelevantScalars("R2 GSTATE", gs, false)
      end
    end
  end
end

local function sectionMainGameStateAbilities()
  local arr = findByClassPattern("MainGameState", 512)
  pgst.log("R2 MGSTATE objects=" .. #arr)
  for _, o in ipairs(arr) do
    local nm = tostring(ue.name(o))
    local cn = tostring(ue.class_name(o))
    if cn ~= "Class" and cn ~= "BlueprintGeneratedClass" then
      pgst.log(string.format("R2 MGSTATE obj=%X name=%s cls=%s", o, nm, cn))
      if not isDefaultName(nm) and cn ~= "Function" and cn ~= "Package" then
        -- StateName is an FText; only read a few safe scalar fields here.
        for _, pn in ipairs({"bIsActive","StatusCheckPhase","bIsAbilityEnding","bEndsFamSkillOnBegin","bBlocksGameMenu"}) do
          local okv, v = pcall(ue.get, o, pn)
          if okv then pgst.log(string.format("R2 MGSTATE %s %s=%s", pn, tostring(ue.name(o)), shortVal(v))) end
        end
        local oks, sv = pcall(ue.get, o, "StateName")
        if oks then pgst.log(string.format("R2 MGSTATE StateName %s=%s", tostring(ue.name(o)), shortVal(sv))) end
      end
    end
  end
end

local function sectionBoard()
  local arr = findByClassPattern("BCS_Board", 64)
  pgst.log("R2 BOARD objects=" .. #arr)
  for _, o in ipairs(arr) do
    local nm = tostring(ue.name(o))
    local cn = tostring(ue.class_name(o))
    pgst.log(string.format("R2 BOARD obj=%X name=%s cls=%s", o, nm, cn))
    if not isDefaultName(nm) and cn ~= "Class" and string.find(cn, "BCS_Board", 1, true) then
      local ok, ab = pcall(ue.get, o, "AbilitySystem")
      pgst.log(string.format("R2 BOARD AbilitySystem=%s", tostring(ab)))
      if ok and type(ab) == "number" and ab ~= 0 then
        pgst.log(string.format("R2 BOARD AbilitySystem name=%s cls=%s", tostring(ue.name(ab)), tostring(ue.class_name(ab))))
      end
      dumpRelevantScalars("R2 BOARD", o, false)
    end
  end
end

local function runAll()
  local fns = {sectionChobi, sectionSubsystems, sectionGamePhase, sectionGameModeAndState, sectionMainGameStateAbilities, sectionBoard}
  for idx, fn in ipairs(fns) do
    local ok, err = pcall(fn)
    pgst.log(string.format("R2 section %d %s", idx, ok and "OK" or ("ERR " .. tostring(err))))
  end
  pgst.log("round_probe2 done")
end

pgst.log("round_probe2 loaded " .. tostring(pgst.version()))
pgst.after(3500, runAll)
