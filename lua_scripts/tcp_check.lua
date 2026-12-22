-- @title: TCP Check
-- @desc: Gateway port scan
local target = "192.168.1.1"
local ports  = { 22, 53, 80, 443, 8080 }

espvil.print("TCP check -> " .. target)
for _, port in ipairs(ports) do
  local ok = espvil.tcp_check(target, port, 400)
  espvil.print(string.format("  :%d -> %s", port, ok and "OPEN" or "CLOSED/FILTERED"))
end

espvil.beep(1600, 50)
