-- ppc_se_input.lua: the Macintosh SE testbed's own ADB keyboard and mouse, for AuroraPPC (macse_ps with
-- mac.cpu=ppc mac.board=se, docs/ppc/06-se.md).
-- SPDX-License-Identifier: MPL-2.0
-- With mac.cpu=ppc the kernel itself is the ADB host on the SE's bus (emu68/src/psmac/psmac_ppc_se.cpp), and
-- what MAME's keyboard and mouse say must come out as the Power Macintosh's ADB keyboard and mouse. This
-- script is se_input.lua's sibling for that: it types a line on MAME's keyboard and moves MAME's mouse at
-- times given in the environment, and takes a snapshot of the SE's screen every 300 frames (five seconds)
-- and after each step.
--   PPC_SE_TYPE="9 5 - ."   the text typed (keys MAME's ADB keyboard has under their unshifted character;
--                           "~" is Return, which also ends the text)
--   PPC_SE_TYPE_AT=6600     the frame the typing starts at (about 60 a second of the host's time)
--   PPC_SE_MOUSE="120,80"   the mouse moved right and down by so many counts, one count a frame
--   PPC_SE_MOUSE_AT=6600    the frame the movement starts at; the button is pressed for a second afterwards
-- A key is held for half a second and the next follows half a second later: MAME's model of the transceiver
-- shows a key only once a frame, and one let go before the host has asked is never seen (se_input.lua).
local machine = manager.machine
local frames, snaps = 0, 0
local text = os.getenv("PPC_SE_TYPE") or ""
local type_at = tonumber(os.getenv("PPC_SE_TYPE_AT") or "0")
local mouse = os.getenv("PPC_SE_MOUSE") or ""
local mouse_at = tonumber(os.getenv("PPC_SE_MOUSE_AT") or "0")
local names = { [" "] = "space", ["~"] = "return" }
local button, mouse_x, mouse_y
local mx, my = 0, 0
local plan, moves = {}, {}
local function port_field(tagpart, name)
  for tag, port in pairs(machine.ioport.ports) do
    if tag:find(tagpart, 1, true) then
      for fname, field in pairs(port.fields) do
        local first = fname:match("^(%S+)") or fname
        if fname:lower() == name:lower() or first:lower() == name:lower() then return field end
      end
    end
  end
end
local function snap(what)
  machine.video:snapshot()
  print(string.format("[ppc_se_input] snap %04d (frame %d): %s", snaps, frames, what))
  snaps = snaps + 1
end
local function at(frame, fn)
  local old = plan[frame]
  plan[frame] = old and function() old() fn() end or fn
end
local function press(frame, name)
  at(frame, function()
    local f = port_field(":macadb:KEY", name)
    if f then f:set_value(1) else print("[ppc_se_input] no key " .. name) end
  end)
  at(frame + 30, function() local f = port_field(":macadb:KEY", name) if f then f:set_value(0) end end)
end
if text ~= "" and type_at > 0 then
  local t = type_at
  for i = 1, #text do
    local c = text:sub(i, i)
    press(t, names[c] or c)
    t = t + 60
  end
  press(t, "return")
  at(t + 120, function() snap("typed: " .. text) end)
end
if mouse ~= "" and mouse_at > 0 then
  local dx, dy = mouse:match("^(-?%d+),(-?%d+)")
  dx, dy = tonumber(dx), tonumber(dy)
  local n = math.max(math.abs(dx), math.abs(dy))
  for i = 1, n do
    moves[mouse_at + i] = { (i <= math.abs(dx)) and (dx > 0 and 1 or -1) or 0, (i <= math.abs(dy)) and (dy > 0 and 1 or -1) or 0 }
  end
  at(mouse_at + n + 60, function() snap("the mouse moved " .. mouse) end)
  at(mouse_at + n + 90, function() if button then button:set_value(1) end end)
  at(mouse_at + n + 150, function() if button then button:set_value(0) end end)
  at(mouse_at + n + 240, function() snap("the button pressed and let go") end)
end
ppc_se_input_sub = emu.add_machine_frame_notifier(function()   -- a global, so that it is not collected
  frames = frames + 1
  if frames == 1 then
    for tag, port in pairs(machine.ioport.ports) do
      if tag == ":macadb:MOUSE0" then for _, f in pairs(port.fields) do button = f end end
      if tag == ":macadb:MOUSE1" then for _, f in pairs(port.fields) do mouse_x = f end end
      if tag == ":macadb:MOUSE2" then for _, f in pairs(port.fields) do mouse_y = f end end
    end
    print(string.format("[ppc_se_input] typing \"%s\" at frame %d, mouse \"%s\" at frame %d; button %s, mouse %s/%s",
      text, type_at, mouse, mouse_at, button and "ok" or "missing", mouse_x and "ok" or "missing", mouse_y and "ok" or "missing"))
  end
  if frames % 300 == 0 then snap("periodic") end
  local m = moves[frames]
  if m and mouse_x and mouse_y then
    mx = (mx + m[1]) % 256; my = (my + m[2]) % 256
    mouse_x:set_value(mx); mouse_y:set_value(my)
  end
  local fn = plan[frames]
  if fn then fn() end
end)
