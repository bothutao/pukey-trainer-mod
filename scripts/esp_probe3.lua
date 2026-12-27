-- ESP probe 3: correctly unpack pcall(ue.call) returns and project real glass root coordinates.
pgst.log("ESP3 start " .. tostring(pgst.version()))
local function hex(s) if type(s) ~= "string" then return "<" .. type(s) .. ">" end return (s:gsub(".", function(c) return string.format("%02X", string.byte(c)) end)) end
local function short(s, n) s = tostring(s or ""); if #s > n then return s:sub(1, n) .. "..." end; return s end
local function log(...) pgst.log("ESP3 " .. string.format(...)) end

local pc = 140670351527936
local okc, cn = pcall(ue.class_name, pc)
local okn, nm = pcall(ue.name, pc)
log("pc=%s class=%s name=%s", tostring(pc), short(cn, 80), short(nm, 120))
if not (okc and tostring(cn):find("PlayerController")) then log("pc invalid"); return end

local okvp, vpok, vpret, vpouts = pcall(ue.call, pc, "GetPlayerViewPoint")
log("GetPlayerViewPoint pcall=%s ok=%s ret=%s outtype=%s", tostring(okvp), tostring(vpok), tostring(vpret), type(vpouts))
if okvp and type(vpouts) == "table" then
  for k, v in pairs(vpouts) do
    if type(v) == "string" then log("vp out %s len=%s hex=%s", tostring(k), tostring(#v), hex(v))
    else log("vp out %s=%s", tostring(k), tostring(v)) end
  end
end

local fnObj = 140651025566784
local okpr, params = pcall(ue.props, fnObj)
if okpr and type(params) == "table" then
  log("Project params count=%d", #params)
  for i, p in ipairs(params) do
    log("param[%d] name=%s type=%s offset=%s size=%s flags=%s", i, tostring(p.name), tostring(p.type), tostring(p.offset), tostring(p.size), tostring(p.flags))
  end
else
  log("ue.props(function) failed: %s", short(params, 160))
end

local gs = game.glasses()
log("glasses count=%d", #gs)
local seen = {}
for i = 1, #gs do
  local g = gs[i]
  local okr, root = pcall(ue.get, g.glass, "RootComponent")
  if okr and type(root) == "number" then
    local x = mem.read(root + 0x110, "f64")
    local y = mem.read(root + 0x118, "f64")
    local z = mem.read(root + 0x120, "f64")
    local key = string.format("%s,%s,%s", tostring(x), tostring(y), tostring(z))
    log("glass[%d] glass=%s root=%s world=(%s,%s,%s)", i, tostring(g.glass), tostring(root), tostring(x), tostring(y), tostring(z))
    if not seen[key] and type(x) == "number" and type(y) == "number" and type(z) == "number" then
      seen[key] = true
      local pok, uok, uret, uouts = pcall(ue.call, pc, "ProjectWorldLocationToScreen", { string.pack("<ddd", x, y, z), false })
      log("project pcall=%s ok=%s ret=%s outtype=%s", tostring(pok), tostring(uok), tostring(uret), type(uouts))
      if type(uouts) == "table" then
        for k, v in pairs(uouts) do
          if type(v) == "string" then
            log("project out %s len=%s hex=%s", tostring(k), tostring(#v), hex(v))
            if #v == 16 then
              local sx, sy = string.unpack("<dd", v)
              log("project out %s unpack=(%s,%s)", tostring(k), tostring(sx), tostring(sy))
            end
          elseif type(v) == "table" then
            local bits = {}
            for j, q in ipairs(v) do bits[#bits + 1] = tostring(q) end
            log("project out %s table=%s", tostring(k), table.concat(bits, ","))
          else
            log("project out %s=%s type=%s", tostring(k), tostring(v), type(v))
          end
        end
      end
    end
  else
    log("glass[%d] root missing err=%s", i, short(root, 100))
  end
end
log("ESP3 done")
