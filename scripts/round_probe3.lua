-- v0.29.0 round/phase state probe stage 3: dump game-specific subsystems' props,
-- current scalar values and function names (read-only).
local targets = {
  "BCS_MainGameSubsystem",
  "BCS_StatusCheckSubsystem",
  "BCS_EventScriptSubsystem",
  "BCS_SearchModeSubsystem",
  "BCS_InputLockSubsystem",
  "BCS_ActorSelectionSubsystem",
  "BCS_BootFlowSubsystem",
  "BCS_ChobiContext",
  "BCS_ChobiLibrary",
}

local scalarTypes = {
  BoolProperty = true, ByteProperty = true, IntProperty = true, EnumProperty = true,
  FloatProperty = true, DoubleProperty = true, ObjectProperty = true, NameProperty = true,
  Int64Property = true, WeakObjectProperty = true
}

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

local function dumpTarget(t, o)
  local nm = tostring(ue.name(o))
  local cn = tostring(ue.class_name(o))
  pgst.log(string.format("R3 DUMP target=%s obj=%X name=%s cls=%s", t, o, nm, cn))
  local ok, props = pcall(ue.props, o)
  if not ok then pgst.log("R3 props ERROR " .. tostring(props)); return end
  pgst.log(string.format("R3 props n=%d", #props))
  local acc = ""
  for _, p in ipairs(props) do
    acc = acc .. string.format("%s:%s@%X sz%s;", tostring(p.name), tostring(p.type), p.offset or 0, tostring(p.size or 0))
    if #acc > 600 then chunk("R3 P ", acc); acc = "" end
  end
  if #acc > 0 then chunk("R3 P ", acc) end

  acc = ""
  local nScalar = 0
  for _, p in ipairs(props) do
    local ty = tostring(p.type)
    if scalarTypes[ty] then
      local okv, v = pcall(ue.get, o, tostring(p.name))
      local sv = okv and shortVal(v) or ("ERR:" .. tostring(v))
      acc = acc .. string.format("%s=%s;", tostring(p.name), sv)
      nScalar = nScalar + 1
      if #acc > 600 then chunk("R3 V ", acc); acc = "" end
    end
  end
  if #acc > 0 then chunk("R3 V ", acc) end
  pgst.log(string.format("R3 scalarCount=%d", nScalar))

  local okf, fns = pcall(ue.functions, o)
  if okf then
    pgst.log(string.format("R3 funcs n=%d", #fns))
    acc = ""
    for _, f in ipairs(fns) do
      acc = acc .. tostring(f.name) .. ";"
      if #acc > 700 then chunk("R3 F ", acc); acc = "" end
    end
    if #acc > 0 then chunk("R3 F ", acc) end
  else
    pgst.log("R3 funcs ERROR " .. tostring(fns))
  end
end

local function runAll()
  for _, t in ipairs(targets) do
    local ok, arr = pcall(ue.find, nil, t, 16)
    if not ok then pgst.log("R3 find ERROR " .. t .. " " .. tostring(arr))
    else
      pgst.log(string.format("R3 target=%s objects=%d", t, #arr))
      for _, o in ipairs(arr) do
        local nm = tostring(ue.name(o))
        local cn = tostring(ue.class_name(o))
        pgst.log(string.format("R3 candidate obj=%X name=%s cls=%s", o, nm, cn))
        local isDefault = string.sub(nm, 1, 9) == "Default__"
        if not isDefault and cn ~= "Class" and cn ~= "Function" and cn ~= "Package" and
           string.find(cn, t, 1, true) then
          local okd, err = pcall(dumpTarget, t, o)
          if not okd then pgst.log("R3 dumpTarget ERROR " .. tostring(err)) end
        end
      end
    end
  end
  pgst.log("round_probe3 done")
end

pgst.log("round_probe3 loaded " .. tostring(pgst.version()))
pgst.after(3000, runAll)
