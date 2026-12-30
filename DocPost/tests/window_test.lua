-- Runs the real window script inside REAPER, reads what it draws and presses its buttons.
-- Settings come from the file "window_test.txt" next to a copy of this script.
local r = reaper
local here = ({r.get_action_context()})[2]:match("^(.*)[\\/]")
local set = {}
for line in io.lines(here .. "/window_test.txt") do local k, v = line:match("^(%w+)=(.*)$") if k then set[k] = v end end
local log = io.open(set.log, "w")
local function say(s) log:write(s .. "\n") log:flush() end

local real_context, real_draw, real_defer = r.get_action_context, gfx.drawstr, r.defer
r.get_action_context = function() return false, set.script end
local seen, steps, step, wait_from = {}, {}, 1, r.time_precise()
gfx.drawstr = function(s) seen[#seen + 1] = {s, gfx.x, gfx.y} return real_draw(s) end
local press = 0
local proxy = setmetatable({}, {__index = function(_, k)
  if press > 0 and k == "mouse_cap" then return press == 2 and 1 or 0 end
  if press > 0 and k == "mouse_x" then return proxy_x end
  if press > 0 and k == "mouse_y" then return proxy_y end
  return gfx_real[k]
end, __newindex = function(_, k, v) gfx_real[k] = v end})
gfx_real = gfx
gfx = proxy

local function find(s)
  for _, v in ipairs(seen) do if v[1] == s then return v end end
  for _, v in ipairs(seen) do if v[1]:find(s, 1, true) then return v end end end
local function screen_text() local t = {} for _, v in ipairs(seen) do t[#t + 1] = v[1] end return table.concat(t, " | ") end
local function click(s) return function()
  local v = find(s)
  if not v then return false end
  say("SCREEN " .. screen_text())
  proxy_x, proxy_y, press = v[2] + 2, v[3] + 2, 2
  return true
end end

for part in set.steps:gmatch("[^;]+") do
  local kind, value = part:match("^(%w+):?(.*)$")
  if kind == "click" then steps[#steps + 1] = click(value)
  elseif kind == "see" then steps[#steps + 1] = function() if find(value) then say("SCREEN " .. screen_text()) return true end end
  elseif kind == "wait" then local at steps[#steps + 1] = function() at = at or r.time_precise() return r.time_precise() - at > tonumber(value) end
  elseif kind == "select" then steps[#steps + 1] = function()
    for i = 0, r.CountTracks(0) - 1 do
      local t = r.GetTrack(0, i)
      local _, name = r.GetSetMediaTrackInfo_String(t, "P_NAME", "", false)
      if name == value then
        r.SelectAllMediaItems(0, false)
        r.SetMediaItemSelected(r.GetTrackMediaItem(t, 0), true)
        return true
      end
    end
  end
  elseif kind == "file" then steps[#steps + 1] = function()
    local take = r.GetActiveTake(r.GetSelectedMediaItem(0, 0))
    local path = r.GetMediaSourceFileName(r.GetMediaItemTake_Source(take), "")
    say("FILE " .. path)
    if not path:find(value, 1, true) then error("another file was expected: " .. value) end
    return true
  end
  elseif kind == "tracks" then steps[#steps + 1] = function()
    say(string.format("PROJECT fps %.3f start %.3f markers %d", r.TimeMap_curFrameRate(0), r.GetProjectTimeOffset(0, false), r.CountProjectMarkers(0)))
    for i = 0, r.CountTracks(0) - 1 do
      local t = r.GetTrack(0, i)
      local _, name = r.GetSetMediaTrackInfo_String(t, "P_NAME", "", false)
      local offline = 0
      for k = 0, r.CountTrackMediaItems(t) - 1 do
        local take = r.GetActiveTake(r.GetTrackMediaItem(t, k))
        if take and r.GetMediaSourceLength(r.GetMediaItemTake_Source(take)) <= 0 then offline = offline + 1 end
      end
      say(string.format("TRACK %s items %d folder %d mute %d vol %.3f offline %d", name, r.CountTrackMediaItems(t),
        r.GetMediaTrackInfo_Value(t, "I_FOLDERDEPTH"), r.GetMediaTrackInfo_Value(t, "B_MUTE"), r.GetMediaTrackInfo_Value(t, "D_VOL"), offline))
    end
    return true
  end end
end

r.defer = function(f)
  return real_defer(function()
    if press > 0 then press = press - 1 end
    local ok, err = xpcall(function()
      if press == 0 and steps[step] then
        if steps[step]() then step, wait_from = step + 1, r.time_precise()
        elseif r.time_precise() - wait_from > 60 then error("step " .. step .. " did not happen. " .. screen_text()) end
      end
      seen = {}
      if not steps[step] then
        say("PASS")
        log:close()
        gfx_real.quit()
        if set.stay ~= "1" then r.Main_OnCommand(40004, 0) end
        steps = nil
        return
      end
      f()
    end, debug.traceback)
    if not ok then say("FAIL " .. tostring(err)) log:close() end
  end)
end
r.SetExtState("DocPost", "test_folder", set.folder, false)
local ok, err = xpcall(function() dofile(set.script) end, debug.traceback)
if not ok then say("FAIL " .. tostring(err)) end
