-- v0.13.0 ue.* reflection self-test. Read-only except setting CurrentPlayerLevel to its current value.
local function run()
  local objs = ue.find("PlayerProgressSubsystem", nil, 16)
  pgst.log("ue_test find PlayerProgressSubsystem count=" .. #objs)
  local pp = nil
  for _, o in ipairs(objs) do
    local cn = tostring(ue.class_name(o))
    local nm = tostring(ue.name(o))
    pgst.log(string.format("ue_test   obj=%X name=%s class=%s", o, nm, cn))
    if cn == "BCS_PlayerProgressSubsystem" then pp = o end
  end
  if not pp then pgst.log("ue_test FAIL no PlayerProgressSubsystem object"); return end

  local props = ue.props(pp)
  pgst.log(string.format("ue_test props=%d name=%s class=%s", #props, tostring(ue.name(pp)), tostring(ue.class_name(pp))))
  local byName = {}
  for _, p in ipairs(props) do byName[p.name] = p end
  local lp = byName.CurrentPlayerLevel
  local cp = byName.CurrentCoins
  local cs = byName.CurrentSkillItems
  if lp then
    local lvl = ue.get(pp, "CurrentPlayerLevel", "i32")
    local coins = cp and ue.get(pp, "CurrentCoins", "i32") or nil
    pgst.log(string.format("ue_test get level=%s (prop off=%X size=%d) coins=%s", tostring(lvl), lp.offset, lp.size, tostring(coins)))
    local ok = ue.set(pp, "CurrentPlayerLevel", lvl, "i32")
    pgst.log("ue_test set same level ok=" .. tostring(ok))
  else
    pgst.log("ue_test FAIL CurrentPlayerLevel prop not found")
  end
  if cs then
    local data = ue.get(pp, "CurrentSkillItems", "u64")
    local n = mem.read(pp + cs.offset + 8, "i32")
    pgst.log(string.format("ue_test CurrentSkillItems off=%X data=%s n=%s", cs.offset, tostring(data), tostring(n)))
  else
    pgst.log("ue_test FAIL CurrentSkillItems prop not found")
  end

  local fns = ue.functions(pp)
  pgst.log("ue_test functions=" .. #fns)
  -- `function` is a Lua keyword; use the table index form.
  local fn = ue["function"](pp, "GetSkillRank")
  pgst.log("ue_test function GetSkillRank=" .. tostring(fn))
  if fn then
    local buf = mem.alloc(16)
    if buf then
      mem.write(buf, "i32", 1)
      local ok = ue.call_raw(pp, fn, buf)
      local ret = mem.read(buf + 4, "i32")
      pgst.log(string.format("ue_test call_raw GetSkillRank(1) ok=%s ret=%s", tostring(ok), tostring(ret)))
      mem.free(buf)
    end
  else
    pgst.log("ue_test FAIL GetSkillRank function not found")
  end
  -- v0.14.0: generic reflected call with automatically packed args
  local ok2, ret2 = ue.call(pp, "GetSkillRank", {1})
  pgst.log(string.format("ue_test ue.call GetSkillRank {1} -> ok=%s ret=%s", tostring(ok2), tostring(ret2)))
  local ok3, ret3 = ue.call(pp, "SetSkillRank", {1, 0})
  pgst.log(string.format("ue_test ue.call SetSkillRank {1,0} -> ok=%s ret=%s", tostring(ok3), tostring(ret3)))
  local ok4, ret4 = ue.call(pp, "GetSkillRank", {1})
  pgst.log(string.format("ue_test ue.call GetSkillRank after set -> ok=%s ret=%s", tostring(ok4), tostring(ret4)))
  local aliasFn = ue.get_function(pp, "GetSkillRank")
  pgst.log("ue_test get_function alias=" .. tostring(aliasFn))
  local assets = ue.find("DA_SkillItemV2", nil, 3)
  pgst.log("ue_test find DA_SkillItemV2 count=" .. #assets)
  if #assets > 0 then
    pgst.log("ue_test   asset1=" .. string.format("%X", assets[1]) .. " name=" .. tostring(ue.name(assets[1])) .. " class=" .. tostring(ue.class_name(assets[1])))
  end
end
pgst.log("ue_test.lua loaded, " .. _VERSION)
pgst.after(1500, run)
