-- Doc Post: a folder with an AAF in, a sorted and checked session out.
-- The work is done by the Python engine; this window starts it and shows how far it is.

local r = reaper
local here = ({r.get_action_context()})[2]:match("^(.*)[\\/]")

-- The installer writes this file next to the script: python=..., engine=...
local config = {}
do
  local f = io.open(here .. "/Doc Post.config", "r")
  if f then
    for line in f:lines() do
      local k, v = line:match("^(%w+)=(.-)%s*$")
      if k then config[k] = v end
    end
    f:close()
  end
end

local ROLES = {
  {"VO", "Narration", 214, 92, 140}, {"DX", "Dialogue", 205, 78, 70}, {"AR", "Archive", 178, 128, 84},
  {"MX", "Music", 88, 168, 96}, {"FX", "Effects", 74, 130, 200}, {"?", "Unsorted", 190, 180, 70},
}

local folder = r.GetExtState("DocPost", "folder")
local clean_speech = r.GetExtState("DocPost", "clean") ~= "0"
local status, status_file = {}, nil
local screen, message = "start", ""
local last_read, started, use_missing = 0, 0, false
local mouse_was_down = false
local W, H = 620, 430

local function quote(s) return '"' .. s:gsub('"', "") .. '"' end

local function read_status()
  if not status_file then return end
  local f = io.open(status_file, "r")
  if not f then return end
  local t = {}
  for line in f:lines() do
    local k, v = line:match("^([%w_]+)=(.*)$")
    if k then t[k] = v end
  end
  f:close()
  if t.state then status = t end
end

local function start_engine(command, extra)
  if not config.python or not config.engine then
    screen, message = "error", "Doc Post is not installed completely: Doc Post.config is missing."
    return
  end
  status = {}
  status_file = r.GetResourcePath() .. "/Doc Post " .. math.floor(r.time_precise() * 1000) .. ".status"
  started = r.time_precise()
  local line = quote(config.python) .. " " .. quote(config.engine .. "\\start.py") .. " " .. command .. " " .. quote(folder) ..
               " --status " .. quote(status_file) .. (extra or "")
  -- -2: run in the background without a window and without waiting
  r.ExecProcess(line, -2)
  screen = command == "scan" and "scanning" or "working"
end

local function forget_status_file()
  if status_file then
    os.remove(status_file)
    os.remove(status_file .. ".cancel")
    os.remove(status_file .. ".part")
  end
  status_file = nil
end

local function choose_folder()
  local ok, path
  if r.JS_Dialog_BrowseForFolder then
    ok, path = r.JS_Dialog_BrowseForFolder("Folder with the AAF", folder)
    ok = ok == 1
  else
    -- Without the js_ReaScriptAPI extension REAPER only offers a file dialog: pick the AAF itself.
    ok, path = r.GetUserFileNameForRead(folder ~= "" and (folder .. "\\") or "", "Choose the AAF", "aaf")
    if ok then path = path:match("^(.*)[\\/]") end
  end
  if ok and path and path ~= "" then
    folder = path
    r.SetExtState("DocPost", "folder", folder, true)
    start_engine("scan")
  end
end

-- Drawing ---------------------------------------------------------------------------------------

local function color(red, green, blue) gfx.set(red / 255, green / 255, blue / 255, 1) end

local function text(x, y, s, size, shade)
  gfx.setfont(1, "Segoe UI", size or 17)
  color(shade or 225, shade or 225, shade or 225)
  gfx.x, gfx.y = x, y
  gfx.drawstr(s)
end

local function fit(s, width, size)
  gfx.setfont(1, "Segoe UI", size or 17)
  if gfx.measurestr(s) <= width then return s end
  while #s > 4 and gfx.measurestr(s .. "...") > width do
    s = s:sub(1, (utf8.offset(s, -1) or #s) - 1)
  end
  return s .. "..."
end

local function wrap(x, y, s, width, size, shade, max_lines)
  gfx.setfont(1, "Segoe UI", size or 17)
  local line, count = "", 0
  for word in s:gmatch("%S+") do
    local try = line == "" and word or line .. " " .. word
    if gfx.measurestr(try) > width and line ~= "" then
      text(x, y, line, size, shade)
      y, line, count = y + (size or 17) + 6, word, count + 1
      if count >= (max_lines or 6) - 1 then break end
    else
      line = try
    end
  end
  text(x, y, fit(line, width, size), size, shade)
  return y + (size or 17) + 6
end

local clicked = false
local function button(x, y, w, h, label, red, green, blue)
  local over = gfx.mouse_x >= x and gfx.mouse_x < x + w and gfx.mouse_y >= y and gfx.mouse_y < y + h
  local lift = over and 22 or 0
  color((red or 70) + lift, (green or 74) + lift, (blue or 82) + lift)
  gfx.rect(x, y, w, h, 1)
  gfx.setfont(1, "Segoe UI", 17)
  local tw, th = gfx.measurestr(label)
  color(245, 245, 245)
  gfx.x, gfx.y = x + (w - tw) / 2, y + (h - th) / 2
  gfx.drawstr(label)
  return over and clicked
end

local function row(y, name, value, shade)
  text(24, y, name, 17, 150)
  text(170, y, fit(value or "", W - 194), 17, shade)
  return y + 25
end

-- Moving clips to another role ------------------------------------------------------------------

local function track_name(t)
  local _, name = r.GetSetMediaTrackInfo_String(t, "P_NAME", "", false)
  return name
end

local function role_folder(role)
  for i = 0, r.CountTracks(0) - 1 do
    local t = r.GetTrack(0, i)
    if r.GetMediaTrackInfo_Value(t, "I_FOLDERDEPTH") == 1 and track_name(t):sub(1, #role[1] + 1) == role[1] .. " " then
      return t, i
    end
  end
end

local function is_original(t)
  local parent = r.GetParentTrack(t)
  return parent and track_name(parent):find("^ORIGINAL") ~= nil
end

local SPEECH = {VO = true, DX = true, AR = true}

-- The same clip in the ORIGINAL folder: same source track, same name, same place.
local function original_of(item)
  local take = r.GetActiveTake(item)
  if not take then return end
  local base = track_name(r.GetMediaItemTrack(item)):gsub("^%S+ ", "", 1)
  local name = r.GetTakeName(take)
  local middle = r.GetMediaItemInfo_Value(item, "D_POSITION") + r.GetMediaItemInfo_Value(item, "D_LENGTH") / 2
  for i = 0, r.CountTracks(0) - 1 do
    local t = r.GetTrack(0, i)
    if is_original(t) and track_name(t) == base then
      for k = 0, r.CountTrackMediaItems(t) - 1 do
        local other = r.GetTrackMediaItem(t, k)
        local start = r.GetMediaItemInfo_Value(other, "D_POSITION")
        local other_take = r.GetActiveTake(other)
        if other_take and r.GetTakeName(other_take) == name and middle > start
            and middle < start + r.GetMediaItemInfo_Value(other, "D_LENGTH") then
          return other
        end
      end
    end
  end
end

-- Speech is cleaned, and cleaning is wrong for music and effects: those get the editor's sound back.
local function restore(item, track)
  local source = original_of(item)
  if not source then return item, false end
  local ok, chunk = r.GetItemStateChunk(source, "", false)
  if not ok then return item, false end
  local new = r.AddMediaItemToTrack(track)
  chunk = chunk:gsub("\n%s*I?GUID [^\n]*", "")
  r.SetItemStateChunk(new, chunk, false)
  r.DeleteTrackMediaItem(r.GetMediaItemTrack(item), item)
  return new, true
end

-- Finds or makes "<role> <source track>" inside the role's folder, with the source track's settings.
local function target_track(role, source)
  local base = track_name(source):gsub("^%S+ ", "", 1)
  local wanted = role[1] .. " " .. base
  local parent, index = role_folder(role)
  local tint = r.ColorToNative(role[3], role[4], role[5]) | 0x1000000
  if not parent then
    index = r.CountTracks(0)
    for i = 0, index - 1 do
      if track_name(r.GetTrack(0, i)):find("^ORIGINAL") then index = i break end
    end
    r.InsertTrackAtIndex(index, false)
    parent = r.GetTrack(0, index)
    r.GetSetMediaTrackInfo_String(parent, "P_NAME", role[1] .. " " .. role[2], true)
    r.SetMediaTrackInfo_Value(parent, "I_CUSTOMCOLOR", tint)
    r.InsertTrackAtIndex(index + 1, false)
    r.SetMediaTrackInfo_Value(parent, "I_FOLDERDEPTH", 1)
    r.SetMediaTrackInfo_Value(r.GetTrack(0, index + 1), "I_FOLDERDEPTH", -1)
  else
    for i = index + 1, r.CountTracks(0) - 1 do
      local t = r.GetTrack(0, i)
      if r.GetParentTrack(t) ~= parent then break end
      if track_name(t) == wanted then return t end
    end
    r.InsertTrackAtIndex(index + 1, false)
  end
  local new = r.GetTrack(0, index + 1)
  local depth = r.GetMediaTrackInfo_Value(new, "I_FOLDERDEPTH")
  -- Copy level, pan and automation, so that a clip sounds the same after the move.
  local ok, chunk = r.GetTrackStateChunk(source, "", false)
  if ok then
    local keep, skip = {}, 0
    for line in chunk:gmatch("[^\n]+") do
      if skip > 0 then
        if line:find("^%s*<") then skip = skip + 1 elseif line:find("^%s*>") then skip = skip - 1 end
      elseif line:find("^%s*<ITEM") then
        skip = 1
      elseif not line:find("^%s*TRACKID") then
        keep[#keep + 1] = line
      end
    end
    r.SetTrackStateChunk(new, table.concat(keep, "\n"), false)
  end
  r.SetMediaTrackInfo_Value(new, "I_FOLDERDEPTH", depth)
  r.GetSetMediaTrackInfo_String(new, "P_NAME", wanted, true)
  r.SetMediaTrackInfo_Value(new, "I_CUSTOMCOLOR", tint)
  return new
end

local function move_selected(role)
  local items = {}
  for i = 0, r.CountSelectedMediaItems(0) - 1 do
    local item = r.GetSelectedMediaItem(0, i)
    if not is_original(r.GetMediaItemTrack(item)) then items[#items + 1] = item end
  end
  if #items == 0 then
    message = "Select clips outside the ORIGINAL folder first."
    return
  end
  r.Undo_BeginBlock()
  r.PreventUIRefresh(1)
  local tint = r.ColorToNative(role[3], role[4], role[5]) | 0x1000000
  local restored, untouched = 0, 0
  for _, item in ipairs(items) do
    local source = r.GetMediaItemTrack(item)
    local was = track_name(source):match("^%S+")
    local target = target_track(role, source)
    if SPEECH[was] and not SPEECH[role[1]] then
      local back
      item, back = restore(item, target)
      if back then restored = restored + 1 end
    elseif SPEECH[role[1]] and not SPEECH[was] then
      untouched = untouched + 1
    end
    if r.GetMediaItemTrack(item) ~= target then r.MoveMediaItemToTrack(item, target) end
    r.SetMediaItemInfo_Value(item, "I_CUSTOMCOLOR", tint)
    r.SetMediaItemSelected(item, true)
  end
  r.PreventUIRefresh(-1)
  r.TrackList_AdjustWindows(false)
  r.UpdateArrange()
  r.Undo_EndBlock("Doc Post: move clips to " .. role[2], -1)
  message = #items .. " clip(s) moved to " .. role[2] .. ". " ..
            (restored > 0 and "They have the editor's sound again. " or "") ..
            (untouched > 0 and "They are not cleaned. " or "") .. "Ctrl+Z takes it back."
end

-- Screens ---------------------------------------------------------------------------------------

local screens = {}

function screens.start()
  text(24, 70, "Choose the AAF the editor sent. Its folder may also hold the audio and the reference video.", 16, 180)
  if button(24, 110, 200, 40, "Choose AAF...", 60, 110, 190) then choose_folder() end
  if folder ~= "" and button(240, 110, 200, 40, "Use the last folder") then start_engine("scan") end
  if folder ~= "" then text(24, 165, fit(folder, W - 48, 15), 15, 130) end
  if role_folder(ROLES[1]) or role_folder(ROLES[2]) or role_folder(ROLES[4]) or role_folder(ROLES[5]) then
    text(24, 215, "This project is a Doc Post session.", 16, 180)
    if button(24, 245, 200, 34, "Correct the sorting") then screen, message = "sort", "" end
  end
end

function screens.scanning()
  text(24, 80, "Looking at the folder...", 19)
end

function screens.summary()
  local y = 62
  y = row(y, "Sequence", status.sequence)
  y = row(y, "From", status.application)
  y = row(y, "Start, length", (status.start or "") .. ",  " .. (status.length or "") .. ",  " .. (status.fps or "") .. " fps")
  y = row(y, "Contents", (status.tracks or "0") .. " tracks, " .. (status.clips or "0") .. " clips, " .. (status.files or "0") .. " files")
  y = row(y, "Tracks", status.names)
  local video = (status.video or ""):match("[^\\/]+$")
  y = row(y, "Video", video or "none, sync can't be checked", video and 225 or 190)
  if tonumber(status.aafs or 1) > 1 then
    y = row(y, "AAF used", (status.aaf or ""):match("[^\\/]+$") .. "  (newest of " .. status.aafs .. ")")
  end
  if tonumber(status.missing or 0) > 0 then
    y = row(y, "Missing", status.missing .. " audio files. Start will list them.")
  end
  text(24, H - 112, "The editor's files are only read. Results go to a \"Doc Post\" folder next to them.", 15, 140)
  if button(24, H - 74, 180, 42, "Start", 60, 140, 80) then start_engine("run", clean_speech and "" or " --no-clean") end
  if button(416, H - 74, 180, 42, clean_speech and "Clean speech: on" or "Clean speech: off") then
    clean_speech = not clean_speech
    r.SetExtState("DocPost", "clean", clean_speech and "1" or "0", true)
  end
  if button(220, H - 74, 180, 42, "Choose another...") then choose_folder() end
end

function screens.working()
  text(24, 80, status.stage or "Starting...", 20)
  local p = tonumber(status.progress or 0) or 0
  color(60, 63, 70)
  gfx.rect(24, 120, W - 48, 22, 1)
  color(80, 150, 100)
  gfx.rect(24, 120, (W - 48) * math.max(0, math.min(1, p)), 22, 1)
  text(24, 152, fit(status.message or "", W - 48, 15), 15, 150)
  local s = math.floor(r.time_precise() - started)
  text(24, 180, string.format("%d:%02d", s // 60, s % 60), 15, 150)
  if button(24, H - 74, 180, 42, "Cancel", 150, 70, 64) then
    local f = io.open(status_file .. ".cancel", "w")
    if f then f:close() end
  end
end

function screens.missing()
  text(24, 62, (status.missing or "?") .. " audio files are missing", 20)
  local y, shown = 96, 0
  for name in (status.names or ""):gmatch("[^|]+") do
    if shown == 9 then text(40, y, "and more", 16, 170) break end
    text(40, y, fit(name, W - 80, 16), 16, 200)
    y, shown = y + 22, shown + 1
  end
  text(24, H - 104, "Put them anywhere in the AAF's folder and try again.", 16, 170)
  if button(24, H - 74, 150, 42, "Try again", 60, 110, 190) then start_engine("run", clean_speech and "" or " --no-clean") end
  if button(188, H - 74, 150, 42, "Copy the list") then
    if r.CF_SetClipboard then
      r.CF_SetClipboard((status.names or ""):gsub("|", "\r\n"))
    else
      r.ShowConsoleMsg((status.names or ""):gsub("|", "\n") .. "\n")
    end
  end
  if button(352, H - 74, 244, 42, "Go on, leave them silent") then start_engine("run", " --allow-missing" .. (clean_speech and "" or " --no-clean")) end
end

function screens.done()
  text(24, 60, "The session is ready", 22)
  local y = 98
  local sync = {ok = "passed, largest error " .. (status.worst or "?") .. " ms", none = "NOT checked, see the report",
                shifted = "passed after moving the video, largest error " .. (status.worst or "?") .. " ms",
                failed = "FAILED, see the red markers"}
  y = row(y, "Sync", sync[status.sync] or "", status.sync == "failed" and 255 or 225)
  local counts = {}
  for _, role in ipairs(ROLES) do
    local n = status["role_" .. (role[1] == "?" and "unsorted" or role[1])] or "0"
    if n ~= "0" then counts[#counts + 1] = role[2] .. " " .. n end
  end
  y = row(y, "Clips", table.concat(counts, ", "))
  if tonumber(status.cleaned or 0) > 0 then
    y = row(y, "Speech", status.cleaned .. " clips cleaned and evened out, " .. (status.filled or "0") .. " pauses filled")
  end
  y = row(y, "To review", (status.review or "0") .. ", each has a marker or a line in the report")
  if button(24, H - 124, 180, 42, "Open the session", 60, 140, 80) then
    -- "noprompt:" is left out, so REAPER still asks about unsaved changes. A new tab keeps the current project.
    r.Main_OnCommand(40859, 0)
    r.Main_openProject(status.project)
    screen, message = "sort", ""
  end
  if button(220, H - 124, 180, 42, "Read the report") then
    r.ExecProcess("explorer.exe " .. quote(status.report), -1)
  end
  if (status.listen or "") ~= "" and button(416, H - 124, 180, 42, "Before and after") then
    r.ExecProcess("explorer.exe " .. quote(status.listen), -1)
  end
  if button(24, H - 70, 180, 36, "Back") then screen = "start" end
end

function screens.sort()
  text(24, 60, "Correct the sorting", 20)
  wrap(24, 92, "Lighter clips are the ones Doc Post was not sure about. Select clips in the session, then press what they are.",
       W - 48, 16, 180)
  local x, y = 24, 150
  for i, role in ipairs(ROLES) do
    if button(x, y, 180, 42, role[2], role[3] * 0.75, role[4] * 0.75, role[5] * 0.75) then move_selected(role) end
    x = x + 194
    if i % 3 == 0 then x, y = 24, y + 54 end
  end
  text(24, 270, r.CountSelectedMediaItems(0) .. " selected", 16, 150)
  text(24, 296, fit(message, W - 48, 16), 16, 210)
  if button(24, H - 70, 180, 36, "Back") then screen, message = "start", "" end
end

function screens.error()
  text(24, 62, "Doc Post stopped", 20)
  wrap(24, 100, message, W - 48, 17, 210, 8)
  if button(24, H - 74, 180, 42, "Back") then screen, message = "start", "" end
end

local function poll()
  if screen ~= "scanning" and screen ~= "working" then return end
  local now = r.time_precise()
  if now - last_read < 0.15 then return end
  last_read = now
  read_status()
  local s = status.state
  if not s and now - started > 60 then
    s, status.message = "error", "The engine did not start. Run the installer again."
  end
  if s == "scanned" then screen = "summary"
  elseif s == "done" or s == "missing" then screen = s
  elseif s == "cancelled" then screen, message = "error", "Stopped. Finished stages are kept, so the next start goes on from there."
  elseif s == "error" then screen, message = "error", status.message or "" end
  if screen ~= "scanning" and screen ~= "working" then forget_status_file() end
end

local function main()
  local char = gfx.getchar()
  if char < 0 or char == 27 then
    if screen == "working" and status_file then
      -- Closing the window stops the work; what is finished stays.
      local f = io.open(status_file .. ".cancel", "w")
      if f then f:close() end
    end
    gfx.quit()
    return
  end
  W, H = math.max(gfx.w, 620), math.max(gfx.h, 400)
  poll()
  local down = gfx.mouse_cap & 1 == 1
  clicked = mouse_was_down and not down
  mouse_was_down = down
  color(38, 40, 45)
  gfx.rect(0, 0, gfx.w, gfx.h, 1)
  text(24, 16, "Doc Post", 26, 245)
  screens[screen]()
  gfx.update()
  r.defer(main)
end

-- The test starts the script with a folder already chosen.
local test = r.GetExtState("DocPost", "test_folder")
gfx.init("Doc Post", W, H, 0, 200, 150)
if test ~= "" then
  r.DeleteExtState("DocPost", "test_folder", false)
  folder = test
  start_engine("scan")
end
main()
