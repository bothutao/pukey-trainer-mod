-- v0.29.0 round/phase probe stage 4: enums, round getter, director/board fields,
-- Chobi condition value ranges. Read-only plus a few const getter ue.call.
local function chunk(tag, s, n)
  n = n or 600
  local i = 1
  while i <= #s do pgst.log(tag .. string.sub(s, i, i + n - 1)); i = i + n end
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

local function isDefault(nm) return string.sub(tostring(nm), 1, 9) == "Default__" end

local scalarTypes = {
  BoolProperty = true, ByteProperty = true, IntProperty = true, EnumProperty = true,
  FloatProperty = true, DoubleProperty = true, ObjectProperty = true, NameProperty = true,
  Int64Property = true, WeakObjectProperty = true
}

local function dumpFields(tag, o, kw)
  local okp, props = pcall(ue.props, o)
  if not okp then pgst.log(tag .. " props ERROR " .. tostring(props)); return end
  local acc = ""
  for _, p in ipairs(props) do
    local nm = tostring(p.name)
    local keep = false
    for _, k in ipairs(kw) do if string.find(nm, k, 1, true) then keep = true; break end end
    if keep then
      local val = ""
      if scalarTypes[tostring(p.type)] then
        local okv, v = pcall(ue.get, o, nm)
        val = "=" .. (okv and shortVal(v) or ("ERR:" .. tostring(v)))
      end
      acc = acc .. string.format("%s:%s@%X%s;", nm, tostring(p.type), p.offset or 0, val)
      if #acc > 600 then chunk(tag .. " F ", acc); acc = "" end
    end
  end
  if #acc > 0 then chunk(tag .. " F ", acc) end
end

local function sectionEnums()
  for _, pat in ipairs({"Phase", "Round", "Turn", "Status", "State", "Game"}) do
    local arr = ue.find(pat, nil, 512)
    local names = {}
    for _, o in ipairs(arr) do
      local cn = tostring(ue.class_name(o))
      if cn == "Enum" then names[#names + 1] = tostring(ue.name(o)) end
    end
    table.sort(names)
    pgst.log(string.format("R4 ENUM pat=%s objects=%d enums=%d", pat, #arr, #names))
    if #names > 0 then chunk("R4 ENUM ", table.concat(names, ",") .. ";") end
  end
end

local function sectionState()
  local sub = nil
  for _, o in ipairs(ue.find(nil, "BCS_MainGameSubsystem", 8)) do
    local nm = tostring(ue.name(o)); local cn = tostring(ue.class_name(o))
    if not isDefault(nm) and cn == "BCS_MainGameSubsystem" then sub = o end
  end
  if not sub then pgst.log("R4 STATE no subsystem instance"); return end
  pgst.log(string.format("R4 STATE subsystem=%X name=%s", sub, tostring(ue.name(sub))))
  for _, pn in ipairs({"CurrentPhase", "CurrentTurn", "bIsGamePhase", "bIsFinished1stCheer", "FamRuleGauge", "bIsEventScene", "bWonCoinFlip"}) do
    local ok, v = pcall(ue.get, sub, pn)
    pgst.log(string.format("R4 STATE %s=%s (ok=%s)", pn, ok and shortVal(v) or ("ERR:" .. tostring(v)), tostring(ok)))
  end
  local okc, ret = pcall(ue.call, sub, "GetCurrentRoundNumber")
  pgst.log(string.format("R4 STATE GetCurrentRoundNumber ok=%s ret=%s type=%s", tostring(okc), tostring(ret), type(ret)))
  local okc2, ret2 = pcall(ue.call, sub, "GetCurrentGameLevelData")
  pgst.log(string.format("R4 STATE GetCurrentGameLevelData ok=%s ret=%s type=%s", tostring(okc2), tostring(ret2), type(ret2)))
  if okc2 and type(ret2) == "number" and ret2 ~= 0 then
    pgst.log(string.format("R4 STATE LevelData name=%s cls=%s", tostring(ue.name(ret2)), tostring(ue.class_name(ret2))))
  end
  local okd, dir = pcall(ue.get, sub, "MainGameDirector")
  if okd and type(dir) == "number" and dir ~= 0 then
    pgst.log(string.format("R4 STATE MainGameDirector=%s cls=%s name=%s", tostring(dir), tostring(ue.class_name(dir)), tostring(ue.name(dir))))
    dumpFields("R4 DIRECTOR", dir, {"Round","Phase","Turn","Level","Stage","State","Current","Next","Game","Progress","Win","Lose","Result"})
  end
  local okb, board = pcall(ue.get, sub, "Board")
  if okb and type(board) == "number" and board ~= 0 then
    pgst.log(string.format("R4 STATE Board=%s cls=%s name=%s", tostring(board), tostring(ue.class_name(board)), tostring(ue.name(board))))
  end
  local okr, rule = pcall(ue.get, sub, "MainGameRule")
  if okr and type(rule) == "number" and rule ~= 0 then
    pgst.log(string.format("R4 STATE MainGameRule=%s cls=%s name=%s", tostring(rule), tostring(ue.class_name(rule)), tostring(ue.name(rule))))
  end
end

local function sectionChobiVals(className)
  local arr = ue.find(nil, className, 64)
  local out = {}
  for _, o in ipairs(arr) do
    local nm = tostring(ue.name(o))
    if not isDefault(nm) then
      local okv, v = pcall(ue.get, o, "Value")
      local oko, op = pcall(ue.get, o, "Op")
      out[#out + 1] = string.format("%s(value=%s op=%s)", nm, tostring(v), tostring(op))
    end
  end
  table.sort(out)
  pgst.log(string.format("R4 CHOBI %s instances=%d", className, #out))
  chunk("R4 CHOBI ", table.concat(out, ";") .. ";", 600)
end

local function runAll()
  local fns = {sectionEnums, sectionState,
    function() sectionChobiVals("BCS_ChobiCondition_CurrentPhase") end,
    function() sectionChobiVals("BCS_ChobiCondition_CurrentRound") end,
    function() sectionChobiVals("BCS_ChobiCondition_CurrentTurn") end}
  for i, fn in ipairs(fns) do
    local ok, err = pcall(fn)
    pgst.log(string.format("R4 section %d %s", i, ok and "OK" or ("ERR " .. tostring(err))))
  end
  pgst.log("round_probe4 done")
end

pgst.log("round_probe4 loaded " .. tostring(pgst.version()))
pgst.after(3000, runAll)
