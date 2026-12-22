-- @title: Wi-Fi Scan
-- @desc: Scan nearby APs

espvil.beep(1800, 40)
espvil.print("Scanning Wi-Fi APs...")

local aps, err = espvil.wifi_scan(12)

if not aps then
	espvil.print("Wi-Fi scan failed: " .. tostring(err))
	espvil.beep(500, 150)
	return
end

if #aps == 0 then
	espvil.print("No networks found.")
	espvil.beep(1000, 60)
	return
end

espvil.print("Found " .. tostring(#aps) .. " AP(s):")

for i, ap in ipairs(aps) do
	local name = (ap.ssid and #ap.ssid > 0) and ap.ssid or "<hidden>"

	espvil.print(string.format("%d. %s (ch %d, %d dBm)", i, name, ap.channel, ap.rssi))
end

espvil.beep(2200, 60)
