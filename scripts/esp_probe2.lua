-- ESP probe 2: active PlayerController -> camera -> project world points; inspect glass root transform.
pgst.log("ESP2 start " .. tostring(pgst.version()))
local function hex(s) if type(s) ~= "string" then return "<" .. type(s) .. ">" end return (s:gsub(".", function(c) return string.format("%02X", string.byte(c)) end)) end
local function short(s, n) s = tostring(s or ""); if #s > n then return s:sub(1, n) .. "..." end; return s end
local function log(...) pgst.log("ESP2 " .. string.format(...)) end

local pcs = ue.find("PlayerController", nil, 40)
local pc = nil
log("find PlayerController -> %d", #pcs)
for _, o in ipairs(pcs) do
  local okc, cn = pcall(ue.class_name, o)
  local okn, nm = pcall(ue.name, o)
  log("  candidate %s class=%s name=%s", tostring(o), short(cn, 80), short(nm, 120))
  if okc and okn and tostring(cn):find("PlayerController") and not tostring(nm):find("^Default__") and
     not tostring(cn):find("Function") and not tostring(cn):find("Class") then
    pc = o
  end
end
log("pc=%s", tostring(pc))
if not pc then
  -- fallback: known instance address from probe 1 (still same process)
  local fixed = 140670351527936
  local okc, cn = pcall(ue.class_name, fixed)
  local okn, nm = pcall(ue.name, fixed)
  log("fallback %s class=%s name=%s", tostring(fixed), short(cn, 80), short(nm, 120))
  if okc and tostring(cn):find("PlayerController") and okn and not tostring(nm):find("^Default__") then pc = fixed end
end
if not pc then return end
log("pc class=%s name=%s", tostring(ue.class_name(pc)), tostring(ue.name(pc)))

local okp, cam = pcall(ue.get, pc, "PlayerCameraManager")
log("cam get ok=%s cam=%s", tostring(okp), tostring(cam))
if type(cam) == "number" and cam ~= 0 then
  log("cam class=%s name=%s", tostring(ue.class_name(cam)), tostring(ue.name(cam)))
  local okpr, props = pcall(ue.props, cam)
  if okpr and type(props) == "table" then
    local names = {}
    for _, p in ipairs(props) do
      local n = tostring(p.name or "")
      if n:find("Camera") or n:find("View") or n:find("POV") or n:find("Fov") or n:find("Cache") then
        names[#names + 1] = n .. "@" .. tostring(p.offset) .. "/" .. tostring(p.size) .. ":" .. tostring(p.type)
      end
    end
    log("cam interesting props: " .. table.concat(names, " | "))
  end
end

local okvp, rv, outs = pcall(ue.call, pc, "GetPlayerViewPoint")
log("GetPlayerViewPoint ok=%s rettype=%s outtype=%s", tostring(okvp), type(rv), type(outs))
if okvp then
  if type(rv) == "string" then log("viewpoint ret hex=%s", hex(rv)) else log("viewpoint ret=%s", tostring(rv)) end
  if type(outs) == "table" then
    for k, v in pairs(outs) do
      if type(v) == "string" then log("viewpoint out %s=%s hex=%s", tostring(k), tostring(#v), hex(v))
      else log("viewpoint out %s=%s type=%s", tostring(k), tostring(v), type(v)) end
    end
  end
end

local gs = game.glasses()
log("glasses count=%s", tostring(#gs))
for i = 1, #gs do
  local g = gs[i]
  log("glass[%d] addr=%s lat=%s", i, tostring(g.glass), tostring(g.lateral))
  local okr, root = pcall(ue.get, g.glass, "RootComponent")
  log("glass root get ok=%s root=%s", tostring(okr), tostring(root))
  if type(root) == "number" and root ~= 0 then
    local vals = {}
    for j = 0, 7 do vals[#vals + 1] = string.format("%.3f", (mem.read(root + 0x108 + j * 8, "f64") or -9e99)) end
    log("root +0x108..0x140 f64: " .. table.concat(vals, ", "))
    local okpr, props = pcall(ue.props, root)
    if okpr and type(props) == "table" then
      local names = {}
      for _, p in ipairs(props) do
        local n = tostring(p.name or "")
        if n:find("Location") or n:find("Transform") or n:find("Rotation") or n:find("Scale") or n:find("World") then
          names[#names + 1] = n .. "@" .. tostring(p.offset) .. "/" .. tostring(p.size) .. ":" .. tostring(p.type)
        end
      end
      log("root interesting props: " .. table.concat(names, " | "))
    end
  end
end

-- Probe ProjectWorldLocationToScreen with a few candidate points (will only be meaningful if the signature packs).
if type(pc) == "number" then
  local okf, fns = pcall(ue.functions, pc)
  local found = nil
  if okf and type(fns) == "table" then
    for _, f in ipairs(fns) do if f.name == "ProjectWorldLocationToScreen" then found = f; break end end
  end
  log("ProjectWorldLocationToScreen function=%s", tostring(found and found.address or "nil"))
  local function try_project(tag, x, y, z)
    local ok, ret, po = pcall(ue.call, pc, "ProjectWorldLocationToScreen", { string.pack("<ddd", x, y, z), false })
    log("project %s (%s,%s,%s) ok=%s ret=%s", tag, tostring(x), tostring(y), tostring(z), tostring(ok), tostring(ret))
    if ok and type(po) == "table" then
      for k, v in pairs(po) do
        if type(v) == "string" then log("project %s out %s len=%s hex=%s", tag, tostring(k), tostring(#v), hex(v))
        else log("project %s out %s=%s", tag, tostring(k), tostring(v)) end
      end
    end
  end
  try_project("origin", 0, 0, 0)
end
log("ESP2 done")
