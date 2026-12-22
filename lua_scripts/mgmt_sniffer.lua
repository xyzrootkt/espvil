-- @title: MGMT Sniffer
-- @desc: Promiscuous RX counter
if not espvil.sniffer_set or not espvil.sniffer_count then
  espvil.print("Sniffer API missing in firmware.")
  return
end

espvil.print("Starting MGMT sniffer for 5s...")
espvil.sniffer_set(true)
for i = 1, 5 do
  espvil.delay_ms(1000)
  espvil.print(string.format("t=%ds | MGMT=%d", i, espvil.sniffer_count()))
end
espvil.sniffer_set(false)
espvil.print("Sniffer stopped.")
espvil.beep(2000, 60)
