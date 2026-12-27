-- v0.31.0 memory scan self-test.
pgst.log("MEMSCAN_TEST loaded " .. tostring(pgst.version()))

local addr = mem.alloc(64)
pgst.log(string.format("MEMSCAN_TEST alloc addr=%s", tostring(addr)))
if not addr then return end
local marker = 111222333
mem.write(addr, "i32", marker)
mem.write(addr + 4, "i32", 0)

local t0 = pgst.now()
local n1 = mem.first_scan("i32", marker, { limit = 200000 })
local dt1 = pgst.now() - t0
pgst.log(string.format("MEMSCAN_TEST first i32 %d -> count=%s time_ms=%s truncated=%s", marker, tostring(n1), tostring(dt1), tostring(mem.scan_truncated())))
local list = mem.scan_results(0, 200)
local found = false
for i, e in ipairs(list) do
  if e.address == addr then found = true end
  if i <= 16 then
    pgst.log(string.format("MEMSCAN_TEST result[%d] addr=%s value=%s", i, tostring(e.address), tostring(e.value)))
  end
end
pgst.log("MEMSCAN_TEST own addr found=" .. tostring(found) .. " scan_count=" .. tostring(mem.scan_count()))

mem.write(addr, "i32", marker + 1)
local n2 = mem.next_scan("changed")
pgst.log("MEMSCAN_TEST next changed -> " .. tostring(n2))
local n3 = mem.next_scan("exact", marker + 1)
pgst.log("MEMSCAN_TEST next exact -> " .. tostring(n3))

mem.write(addr, "i32", marker + 100)
local n4 = mem.next_scan("increased")
pgst.log("MEMSCAN_TEST next increased -> " .. tostring(n4))

mem.write(addr, "i32", marker + 50)
local n5 = mem.next_scan("decreased")
pgst.log("MEMSCAN_TEST next decreased -> " .. tostring(n5))

local n6 = mem.next_scan("range", marker + 40, marker + 60)
pgst.log("MEMSCAN_TEST next range 40..60 -> " .. tostring(n6))

-- A second scan in a tiny explicit range to verify min/max opts and f32.
local fa = mem.alloc(32)
mem.write(fa, "f32", 123.5)
local nf = mem.first_scan("f32", 123.5, { min = fa - 16, max = fa + 32 })
pgst.log("MEMSCAN_TEST f32 restricted first -> " .. tostring(nf) .. " count=" .. tostring(mem.scan_count()))
local fl = mem.scan_results(0, 4)
for i, e in ipairs(fl) do
  pgst.log(string.format("MEMSCAN_TEST f32 result[%d] addr=%s value=%s", i, tostring(e.address), tostring(e.value)))
end
