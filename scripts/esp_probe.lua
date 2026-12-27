-- ESP projection probe (v0.31.0): discover PlayerController / CameraManager / projection functions.
pgst.log("ESP_PROBE start " .. tostring(pgst.version()))
local function short(s, n) s = tostring(s or ""); if #s > n then return s:sub(1, n) .. "..." end; return s end
local function log_obj(tag, obj)
  local ok, cn = pcall(ue.class_name, obj)
  local ok2, nm = pcall(ue.name, obj)
  pgst.log(string.format("ESP_PROBE %s addr=%s class=%s name=%s", tag, tostring(obj), short(cn, 80), short(nm, 120)))
end
local function interesting_fns(obj, tag)
  local ok, fns = pcall(ue.functions, obj)
  if not ok or type(fns) ~= "table" then pgst.log("ESP_PROBE fns fail " .. tag .. " err=" .. short(fns, 120)); return end
  local picked = {}
  for _, f in ipairs(fns) do
    local n = tostring(f.name or "")
    if n:find("[Cc]amera") or n:find("Project") or n:find("Screen") or n:find("ViewTarget") or n:find("PlayerView") then
      picked[#picked + 1] = n .. "@" .. tostring(f.address)
    end
  end
  pgst.log("ESP_PROBE " .. tag .. " fn_count=" .. tostring(#fns) .. " picked=" .. tostring(#picked))
  for i = 1, math.min(#picked, 30) do pgst.log("ESP_PROBE " .. tag .. " fn " .. picked[i]) end
end
local function interesting_props(obj, tag)
  local ok, props = pcall(ue.props, obj)
  if not ok or type(props) ~= "table" then pgst.log("ESP_PROBE props fail " .. tag .. " err=" .. short(props, 120)); return end
  local picked = {}
  for _, p in ipairs(props) do
    local n = tostring(p.name or "")
    if n:find("Camera") or n:find("View") or n:find("Control") or n:find("Pawn") or n:find("LocalPlayer") or n:find("Player") then
      picked[#picked + 1] = n .. ":" .. tostring(p.type) .. "@" .. tostring(p.offset) .. "/" .. tostring(p.size) .. "=" .. tostring(p.address)
    end
  end
  pgst.log("ESP_PROBE " .. tag .. " props=" .. tostring(#props) .. " picked=" .. tostring(#picked))
  for i = 1, math.min(#picked, 30) do pgst.log("ESP_PROBE " .. tag .. " prop " .. picked[i]) end
end

local function scan(kind, pattern, limit)
  local ok, list = pcall(ue.find, pattern, kind, limit)
  if not ok then pgst.log("ESP_PROBE find fail " .. tostring(pattern) .. " " .. short(list, 120)); return {} end
  pgst.log("ESP_PROBE find " .. tostring(kind) .. " / " .. tostring(pattern) .. " -> " .. tostring(#list))
  for i = 1, math.min(#list, 16) do log_obj("hit" .. i, list[i]) end
  return list or {}
end

local pcs = scan("PlayerController", nil, 16)
local pcs2 = scan(nil, "PlayerController", 24)
local cams = scan(nil, "CameraManager", 24)
local pcInstances = {}
for _, l in ipairs({ pcs, pcs2, cams }) do
  for _, o in ipairs(l) do
    local ok, cn = pcall(ue.class_name, o)
    if ok and type(cn) == "string" and not cn:find("Default__") and not cn:find("Function") then
      pcInstances[#pcInstances + 1] = o
    end
  end
end
-- de-dupe
local seen = {}
for _, o in ipairs(pcInstances) do
  if not seen[o] then
    seen[o] = true
    log_obj("candidate", o)
    interesting_props(o, "cand")
    interesting_fns(o, "cand")
  end
end

local gs = scan(nil, "GameplayStatics", 16)
for _, o in ipairs(gs) do
  local ok, cn = pcall(ue.class_name, o)
  if ok and (cn == "GameplayStatics" or cn == "BlueprintFunctionLibrary") then interesting_fns(o, "gs:" .. short(cn, 30)) end
end

pgst.log("ESP_PROBE done")
