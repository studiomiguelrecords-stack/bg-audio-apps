-- Doc Post: choose the film once, and get its finished sound with the session it was made in.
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
local where = r.GetExtState("DocPost", "where")
local styles = {{"documentary", "Documentary"}, {"reality", "Reality"}, {"film", "Film"}}
local style = 1
for i, s in ipairs(styles) do if s[1] == r.GetExtState("DocPost", "style") then style = i end end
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
  screen = "working"
end

local function forget_status_file()
  if status_file then
    os.remove(status_file)
    os.remove(status_file .. ".cancel")
    os.remove(status_file .. ".part")
  end
  status_file = nil
end

-- "" is automatic; the others are the lines of places.txt.
local places = {{"", "YouTube, TV sound to match"}}
do
  local f = config.engine and io.open(config.engine .. "/places.txt", "r")
  for line in f and f:lines() or function() end do
    local code, name = line:match("^%s*(%w+)%s*=%s*([^,]+),")
    if code then places[#places + 1] = {code:lower(), "YouTube and " .. name} end
  end
  if f then f:close() end
end

local function place_index()
  for i, p in ipairs(places) do if p[1] == where then return i end end
  return 1
end

local function make_film(more)
  local code = places[place_index()][1]
  start_engine("run", (more or "") ..  " --style " .. styles[style][1] .. (code ~= "" and " --for " .. code or "") .. (clean_speech and "" or " --no-clean"))
end

local function take(path)
  folder = path                         -- the film: its AAF, its video or its folder
  r.SetExtState("DocPost", "folder", folder, true)
  make_film()
end

local function choose_film()
  -- An empty filter shows every kind of file; the engine says so when it can't use one.
  local ok, path = r.GetUserFileNameForRead(folder:match("^(.*[\\/])") or "", "Choose the film: its AAF or its video", "")
  if ok and path ~= "" then take(path) end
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
    -- Everything but the narrator lives inside the DME folder, so that it dips under the narrator.
    for i = 0, r.CountTracks(0) - 1 do
      if role[1] ~= "VO" and track_name(r.GetTrack(0, i)):find("^DME ") then index = i + 1 break end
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

-- Sounds from the browser ------------------------------------------------------------------------

local sounds, sounds_size, sounds_read = {}, nil, 0
local auto_insert = r.GetExtState("DocPost", "auto_insert") ~= "0"

-- The button in the browser adds a line to Sounds.txt for every sound it downloads.
local function read_sounds()
  if not config.sounds or r.time_precise() - sounds_read < 0.5 then return end
  sounds_read = r.time_precise()
  local f = io.open(config.sounds .. "/Sounds.txt", "rb")
  local all = f and f:read("a") or ""
  if f then f:close() end
  if #all == sounds_size or (all ~= "" and all:sub(-1) ~= "\n") then return end
  local first, before = sounds_size == nil, #sounds
  sounds_size, sounds = #all, {}
  for line in all:gmatch("[^\n]+") do
    local t = {}
    for v in (line .. "\t"):gmatch("(.-)\t") do t[#t + 1] = v end
    if #t >= 8 then
      sounds[#sounds + 1] = {path = t[1], title = t[2], seconds = tonumber(t[3]) or 0, peak = tonumber(t[4]) or 0,
                             use = t[5], licence = t[6], author = t[7], link = t[8]}
    end
  end
  return not first and #sounds > before and before + 1 or nil
end

-- A track of its own inside the Effects folder, so a sound dips under the narrator and lands in the effects stem.
local function sounds_track(from, to)
  for i = 0, r.CountTracks(0) - 1 do
    local t = r.GetTrack(0, i)
    if track_name(t):find("^FX Downloaded") then
      local free = true
      for k = 0, r.CountTrackMediaItems(t) - 1 do
        local item = r.GetTrackMediaItem(t, k)
        local a = r.GetMediaItemInfo_Value(item, "D_POSITION")
        if a < to and a + r.GetMediaItemInfo_Value(item, "D_LENGTH") > from then free = false break end
      end
      if free then return t end
    end
  end
  local _, at = role_folder(ROLES[5])
  if not at then
    for i = 0, r.CountTracks(0) - 1 do
      if track_name(r.GetTrack(0, i)):find("^DME ") then at = i break end
    end
  end
  at = at and at + 1 or r.CountTracks(0)
  r.InsertTrackAtIndex(at, false)
  local new = r.GetTrack(0, at)
  r.GetSetMediaTrackInfo_String(new, "P_NAME", "FX Downloaded", true)
  r.SetMediaTrackInfo_Value(new, "I_CUSTOMCOLOR", r.ColorToNative(ROLES[5][3], ROLES[5][4], ROLES[5][5]) | 0x1000000)
  return new
end

local USE = {free = "free to use", credit = "name the author", limited = "limited licence", no = "NOT CLEARED"}

local function insert_sound(s)
  local source = r.file_exists(s.path) and r.PCM_Source_CreateFromFile(s.path)
  if not source then message = "The file is gone: " .. s.path return end
  r.Undo_BeginBlock()
  local at = r.GetCursorPosition()
  local length = r.GetMediaSourceLength(source)
  local item = r.AddMediaItemToTrack(sounds_track(at, at + length))
  local take = r.AddTakeToMediaItem(item)
  r.SetMediaItemTake_Source(take, source)
  r.SetMediaItemInfo_Value(item, "D_POSITION", at)
  r.SetMediaItemInfo_Value(item, "D_LENGTH", length)
  -- Sounds from the web are often as loud as they can be. The peak goes to -12 dB, on the item's own volume.
  r.SetMediaItemInfo_Value(item, "D_VOL", 10 ^ (math.min(0, -12 - s.peak) / 20))
  local cleared = s.use == "free" or s.use == "credit"
  r.GetSetMediaItemTakeInfo_String(take, "P_NAME", (cleared and "" or USE[s.use] and USE[s.use] .. " - " or "NOT CLEARED - ") .. s.title, true)
  r.GetSetMediaItemInfo_String(item, "P_NOTES", s.title .. "\r\n" .. s.author .. "\r\n" .. s.licence .. "\r\n" .. s.link, true)
  if not cleared then r.SetMediaItemInfo_Value(item, "I_CUSTOMCOLOR", r.ColorToNative(220, 60, 50) | 0x1000000) end
  r.UpdateItemInProject(item)
  r.UpdateArrange()
  r.PCM_Source_BuildPeaks(source, 0)
  r.Undo_EndBlock("Doc Post: add a downloaded sound", -1)
  message = "Added at the cursor: " .. s.title
end

local function search(address, tail)
  local ok, words = r.GetUserInputs("Find a sound", 1, "What sound?,extrawidth=180", r.GetExtState("DocPost", "sound"))
  if not ok or words:match("^%s*$") then return end
  r.SetExtState("DocPost", "sound", words, false)
  words = words:gsub("[^%w]", function(c) return string.format("%%%02X", c:byte()) end)
  -- rundll32 hands the address to the browser without a command line that could be misread.
  r.ExecProcess('rundll32.exe url.dll,FileProtocolHandler "' .. address .. words .. tail .. '"', -1)
end

-- Screens ---------------------------------------------------------------------------------------

local screens = {}

function screens.start()
  text(24, 66, "Choose the film. The rest is done for you.", 20)
  wrap(24, 100, "The editor's AAF with its sound and video in the same folder, or just the video. You can also drop the film or its folder here. The files are only read.",
       W - 48, 16, 180)
  if button(24, 172, 200, 46, "Choose the film", 200, 140, 40) then choose_film() end
  if folder ~= "" and button(240, 172, 200, 46, "The last film again") then make_film() end
  if folder ~= "" then text(24, 228, fit(folder, W - 48, 15), 15, 130) end
  if button(24, 262, 200, 34, clean_speech and "Mix the film: on" or "Mix the film: off") then
    clean_speech = not clean_speech
    r.SetExtState("DocPost", "clean", clean_speech and "1" or "0", true)
  end
  text(240, 270, clean_speech and "Cleans the speech, mixes and exports" or "Only sorts the clips and checks sync", 15, 150)
  if button(24, 304, 260, 34, places[place_index()][2]) then
    where = places[place_index() % #places + 1][1]
    r.SetExtState("DocPost", "where", where, true)
  end
  if button(300, 304, 160, 34, styles[style][2]) then
    style = style % #styles + 1
    r.SetExtState("DocPost", "style", styles[style][1], true)
  end
  text(476, 312, "Press to change", 15, 150)
  if button(240, 346, 200, 34, "Sounds from the browser") then screen, message = "sounds", "" end
  if role_folder(ROLES[1]) or role_folder(ROLES[2]) or role_folder(ROLES[4]) or role_folder(ROLES[5]) then
    if button(24, 346, 200, 34, "Correct the sorting") then screen, message = "sort", "" end
  end
end

function screens.sounds()
  text(24, 60, "Sounds from the browser", 20)
  if button(24, 96, 180, 38, "Find on Freesound", 60, 110, 190) then
    search("https://freesound.org/search/?q=", "&f=license%3A%22Creative+Commons+0%22")
  end
  if button(218, 96, 180, 38, "Find on YouTube", 60, 110, 190) then
    search("https://www.youtube.com/results?search_query=", "+sound+effect&sp=EgIwAQ%3D%3D")
  end
  if button(412, 96, 184, 38, auto_insert and "Add by itself: on" or "Add by itself: off") then
    auto_insert = not auto_insert
    r.SetExtState("DocPost", "auto_insert", auto_insert and "1" or "0", true)
  end
  if not config.sounds then
    wrap(24, 150, "The sounds folder is not set up. Run the Doc Post installer again.", W - 48, 16, 210)
  elseif #sounds == 0 then
    wrap(24, 150, "Press Sound to REAPER on a page in the browser. The sound comes here" ..
         (auto_insert and " and goes in at the cursor." or "."), W - 48, 16, 180)
  end
  local y = 148
  for i = #sounds, math.max(1, #sounds - 4), -1 do
    local s = sounds[i]
    text(24, y + 1, fit(s.title, W - 340, 16), 16, 225)
    text(W - 300, y + 1, string.format("%.1f s, %s", s.seconds, USE[s.use] or "NOT CLEARED"), 15, 150)
    if button(W - 124, y - 3, 100, 28, "Add") then insert_sound(s) end
    y = y + 35
  end
  text(24, H - 100, fit(message, W - 48, 16), 16, 210)
  if button(24, H - 58, 180, 36, "Back") then screen, message = "start", "" end
  if config.sounds and button(218, H - 58, 180, 36, "Open the folder") then
    r.ExecProcess('explorer.exe "' .. config.sounds .. '"', -1)
  end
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
  -- Dropping a film while another is made would start two.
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
  text(24, H - 104, "Put them anywhere in the film's folder and try again.", 16, 170)
  if button(24, H - 74, 150, 42, "Try again", 60, 110, 190) then make_film() end
  if button(188, H - 74, 150, 42, "Copy the list") then
    if r.CF_SetClipboard then
      r.CF_SetClipboard((status.names or ""):gsub("|", "\r\n"))
    else
      r.ShowConsoleMsg((status.names or ""):gsub("|", "\n") .. "\n")
    end
  end
  if button(352, H - 74, 244, 42, "Go on, leave them silent") then make_film(" --allow-missing") end
end

local function show(path) r.ExecProcess("explorer.exe " .. quote(path), -1) end

function screens.done()
  local made = (status.final or "") ~= ""
  local bad = status.checks == "fail"
  text(24, 60, not made and "The session is ready" or bad and "Finished, but not ready to deliver" or "The film's sound is finished", 22)
  local y = 98
  if made then
    y = row(y, "Loudness", (status.place or "TV") .. " " .. status.tv_loudness .. " LUFS,  YouTube " .. status.web_loudness .. " LUFS")
    y = row(y, "Checks", bad and "NOT passed: " .. (status.failed or "") .. ". See the report" or
            status.passed .. " passed" .. (status.warned ~= "0" and ", " .. status.warned .. " to look at" or ""), bad and 255 or 225)
  end
  local sync = {ok = "passed, largest error " .. (status.worst or "?") .. " ms", none = "not checked, see the report",
                shifted = "passed after moving the video, largest error " .. (status.worst or "?") .. " ms",
                failed = "FAILED, see the red markers"}
  y = row(y, "Editor's sync", sync[status.sync] or "", status.sync == "failed" and 255 or 225)
  local counts = {}
  for _, role in ipairs(ROLES) do
    local n = status["role_" .. (role[1] == "?" and "unsorted" or role[1])] or "0"
    if n ~= "0" then counts[#counts + 1] = role[2] .. " " .. n end
  end
  y = row(y, "Clips", table.concat(counts, ", "))
  y = row(y, "To look at", (status.review or "0") .. ", each has a marker or a line in the report")
  local x, line = 24, H - 172
  local function place(label, red, green, blue)
    local hit = button(x, line, 180, 42, label, red, green, blue)
    x = x + 196
    if x > 430 then x, line = 24, line + 54 end
    return hit
  end
  if (status.video or "") ~= "" and place("Watch the film", 200, 140, 40) then show(status.video) end
  if place("Open the session", 60, 140, 80) then
    -- "noprompt:" is left out, so REAPER still asks about unsaved changes. A new tab keeps the current project.
    r.Main_OnCommand(40859, 0)
    r.Main_openProject(status.project)
    screen, message = "sort", ""
  end
  if made and place("Open the files") then show(status.final) end
  if place("Read the report") then show(status.report) end
  if (status.listen or "") ~= "" and place("Before and after") then show(status.listen) end
  if button(24, H - 58, 180, 36, "Back") then screen = "start" end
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
  if screen ~= "working" then return end
  local now = r.time_precise()
  if now - last_read < 0.15 then return end
  last_read = now
  read_status()
  local s = status.state
  if not s and now - started > 60 then
    s, status.message = "error", "The engine did not start. Run the installer again."
  end
  if s == "done" or s == "missing" then screen = s
  elseif s == "cancelled" then screen, message = "error", "Stopped. Finished stages are kept, so the next start goes on from there."
  elseif s == "error" then screen, message = "error", status.message or "" end
  if screen ~= "working" then forget_status_file() end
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
  W, H = math.max(gfx.w, 620), math.max(gfx.h, 430)
  poll()
  local fresh = read_sounds()
  if fresh and auto_insert and screen ~= "working" then
    for i = fresh, #sounds do insert_sound(sounds[i]) end
    screen = "sounds"
  end
  local ok, dropped = gfx.getdropfile(0)
  if ok == 1 then
    gfx.getdropfile(-1)
    if screen ~= "working" then take(dropped) end
  end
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
  make_film()
end
main()
