-- @title: BLE Scan
-- @desc: Passive scan nearby BLE devices

if not espvil.ble_scan then
    espvil.print("BLE API missing in firmware.")
    espvil.beep(500, 150)
    return
end

espvil.beep(1800, 40)
espvil.print("Scanning BLE devices (5s)...")

local devices, err = espvil.ble_scan(5)

if not devices then
    espvil.print("BLE scan failed: " .. tostring(err))
    espvil.beep(500, 150)
    return
end

if #devices == 0 then
    espvil.print("No BLE devices found.")
    espvil.beep(1000, 60)
    return
end

espvil.print("Found " .. tostring(#devices) .. " device(s):")

for i, dev in ipairs(devices) do
    local name = (dev.name and #dev.name > 0) and dev.name or "Unknown"
    local line = string.format("%d. %s [%s] (%d dBm)", i, name, dev.address, dev.rssi)

    if dev.tx_power then
        line = line .. string.format(" tx=%d", dev.tx_power)
    end
    if dev.mfg_id then
        line = line .. string.format(" mfg=0x%04X", dev.mfg_id)
    end

    espvil.print(line)
end

espvil.beep(2200, 60)
