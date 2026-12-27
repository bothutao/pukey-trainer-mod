-- v0.26.0 FText input test using the pure UKismetTextLibrary conversions.
-- The native g_kismetTextCdo is set by the scanner after injection; wait for it
-- (about 2s) instead of calling FText construction at the exact load frame.
pgst.log("ftext_input_test.lua loaded " .. tostring(pgst.version()))
pgst.after(2200, function()
  local klib = nil
  local found = ue.find("KismetTextLibrary", nil, 32)
  for _, o in ipairs(found) do
    if ue.class_name(o) == "KismetTextLibrary" then klib = o; break end
  end
  pgst.log(string.format("ftext_input_test begin KismetTextLibrary find=%d cdo=%s", #found, tostring(klib and string.format("%X", klib) or "nil")))
  if not klib then return end

  local sample = "你好 FText! 来自 Lua 的字符串"
  -- Conv_TextToString's InText is TextProperty: pass Lua string -> should construct a real FText.
  local ok, out = ue.call(klib, "Conv_TextToString", { sample })
  pgst.log(string.format("ftext_input_test Conv_TextToString(TextProperty input string) ok=%s equal=%s out=%s", tostring(ok), tostring(out == sample), tostring(out)))

  -- Reverse direction: FString -> FText return -> decoded string.
  local ok2, back = ue.call(klib, "Conv_StringToText", { sample })
  pgst.log(string.format("ftext_input_test Conv_StringToText(FString) -> retType=%s retValue=%s", type(back), tostring(back)))

  -- Empty string should also be a valid FText input.
  local ok3, emptyOut = ue.call(klib, "Conv_TextToString", { "" })
  pgst.log(string.format("ftext_input_test empty FText input ok=%s valueType=%s isEmpty=%s", tostring(ok3), type(emptyOut), tostring(emptyOut == "")))
end)
