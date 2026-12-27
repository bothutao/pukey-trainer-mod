-- v0.27.0 drink_before snapshot event verification.
pgst.log("drink_before_test loaded " .. tostring(pgst.version()))
pgst.on_event("drink_before", function(side, original)
  pgst.log(string.format("drink_before_test EVENT drink_before side=%s original=%s", tostring(side), tostring(original)))
end)
pgst.on_event("drink", function(side, current)
  pgst.log(string.format("drink_before_test EVENT drink side=%s current=%s", tostring(side), tostring(current)))
end)
