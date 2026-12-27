-- v0.29.0 game round/phase state discovery probe (stage 1).
-- Read-only: only ue.find / ue.name / ue.class_name / ue.props / ue.functions.
local patterns = {"GameState","GameMode","GameInstance","Round","Phase","Turn","Match","Board","Session","State","Flow","Controller","Rule","Stage","Result","Winner"}
local classPatterns = {"Round","Phase","Turn","GameState","GameMode","Match","Board","Flow","Session"}
local seen = {}
local list = {}
local byClass = {}

local function chunk(tag, s, n)
  n = n or 600
  local i = 1
  while i <= #s do
    pgst.log(tag .. string.sub(s, i, i + n - 1))
    i = i + n
  end
end

local function add(obj, pat, mode)
  if seen[obj] then return end
  seen[obj] = true
  local nm = tostring(ue.name(obj))
  local cn = tostring(ue.class_name(obj))
  list[#list + 1] = { o = obj, nm = nm, cn = cn }
  local bc = byClass[cn]
  if not bc then bc = { n = 0, sample = nm }; byClass[cn] = bc end
  bc.n = bc.n + 1
  pgst.log(string.format("RPROBE A %s pat=%s obj=%X name=%s cls=%s", mode, pat, obj, nm, cn))
end

local function scan()
  for _, pat in ipairs(patterns) do
    local arr = ue.find(pat, nil, 32)
    pgst.log(string.format("RPROBE A name pat=%s n=%d", pat, #arr))
    for _, o in ipairs(arr) do add(o, pat, "N") end
  end
  for _, pat in ipairs(classPatterns) do
    local arr = ue.find(nil, pat, 24)
    pgst.log(string.format("RPROBE A class pat=%s n=%d", pat, #arr))
    for _, o in ipairs(arr) do add(o, pat, "C") end
  end
  local names = {}
  for k in pairs(byClass) do names[#names + 1] = k end
  table.sort(names)
  for _, k in ipairs(names) do
    pgst.log(string.format("RPROBE A classSummary cls=%s count=%d sample=%s", k, byClass[k].n, byClass[k].sample))
  end
  pgst.log("RPROBE A done unique=" .. tostring(#list) .. " classes=" .. tostring(#names))
end

local function dumpInteresting()
  local kw = {"Round","Phase","Turn","Match","State","GameMode","GameInstance","Board","Flow","Rule","Session","Controller","Manager","Stage"}
  local dumped = {}
  for _, e in ipairs(list) do
    if e.cn ~= "Class" and e.cn ~= "Function" and e.cn ~= "Package" and e.cn ~= "ScriptStruct" then
      local interesting = false
      for _, k in ipairs(kw) do
        if string.find(e.cn, k, 1, true) then interesting = true; break end
      end
      if interesting and not dumped[e.cn] then
        dumped[e.cn] = true
        pgst.log(string.format("RPROBE B dump class=%s obj=%X name=%s", e.cn, e.o, e.nm))
        local okp, props = pcall(ue.props, e.o)
        if okp then
          pgst.log(string.format("RPROBE B props n=%d", #props))
          local acc = ""
          for _, p in ipairs(props) do
            acc = acc .. string.format("%s:%s@%X sz%d;", tostring(p.name), tostring(p.type), p.offset or 0, p.size or 0)
            if #acc > 600 then chunk("RPROBE B P ", acc); acc = "" end
          end
          if #acc > 0 then chunk("RPROBE B P ", acc) end
        else
          pgst.log("RPROBE B props ERR " .. tostring(props))
        end
        local okf, fns = pcall(ue.functions, e.o)
        if okf then
          pgst.log(string.format("RPROBE B funcs n=%d", #fns))
          local facc = ""
          for _, f in ipairs(fns) do
            local nm = tostring(f.name)
            local keep = false
            for _, k in ipairs(kw) do
              if string.find(nm, k, 1, true) then keep = true; break end
            end
            if keep then
              facc = facc .. nm .. ";"
              if #facc > 700 then chunk("RPROBE B F ", facc); facc = "" end
            end
          end
          if #facc > 0 then chunk("RPROBE B F ", facc) end
        else
          pgst.log("RPROBE B funcs ERR " .. tostring(fns))
        end
      end
    end
  end
  pgst.log("RPROBE B done dumped=" .. tostring(#dumped))
end

pgst.log("round_probe loaded " .. tostring(pgst.version()))
pgst.after(3500, function()
  local ok, err = pcall(scan)
  if not ok then pgst.log("RPROBE scan ERROR " .. tostring(err)) end
  pgst.after(800, function()
    local ok2, err2 = pcall(dumpInteresting)
    if not ok2 then pgst.log("RPROBE dump ERROR " .. tostring(err2)) end
    pgst.log("round_probe done")
  end)
end)
