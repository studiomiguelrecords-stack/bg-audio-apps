-- @description BG Vocal Lab: send the selected tracks into one plugin
-- @about
--   Select your vocal tracks, the lead first in the list, and run this action.
--   It makes a track with BG Vocal Lab and sends every selected track to an
--   input of its own. One undo step takes everything back.

local MOST = 8
local count = reaper.CountSelectedTracks(0)
if count == 0 or count > MOST then
  reaper.MB("Select between 1 and " .. MOST .. " vocal tracks. The first one is the lead.", "BG Vocal Lab", 0)
  return
end

local tracks, last = {}, 0
for i = 0, count - 1 do
  tracks[i + 1] = reaper.GetSelectedTrack(0, i)
  last = math.max(last, reaper.GetMediaTrackInfo_Value(tracks[i + 1], "IP_TRACKNUMBER"))
end

reaper.Undo_BeginBlock()
reaper.PreventUIRefresh(1)
-- At the end of the project, so that it never lands inside a folder.
local at = reaper.CountTracks(0)
reaper.InsertTrackAtIndex(at, true)
local mix = reaper.GetTrack(0, at)
reaper.GetSetMediaTrackInfo_String(mix, "P_NAME", "Vocal Mix", true)
reaper.SetMediaTrackInfo_Value(mix, "I_NCHAN", 2 * MOST)
local fx = reaper.TrackFX_AddByName(mix, "VST3:BG Vocal Lab", false, -1)

if fx < 0 then
  reaper.DeleteTrack(mix)
  reaper.PreventUIRefresh(-1)
  reaper.Undo_EndBlock("BG Vocal Lab: mix selected tracks", -1)
  reaper.MB("BG Vocal Lab was not found. Install it, then let REAPER scan for new plugins.", "BG Vocal Lab", 0)
  return
end

for i, track in ipairs(tracks) do
  local send = reaper.CreateTrackSend(track, mix)
  reaper.SetTrackSendInfo_Value(track, 0, send, "D_VOL", 1)
  reaper.SetTrackSendInfo_Value(track, 0, send, "I_SENDMODE", 0) -- After the fader and the effects.
  reaper.SetTrackSendInfo_Value(track, 0, send, "I_SRCCHAN", 0)
  reaper.SetTrackSendInfo_Value(track, 0, send, "I_DSTCHAN", 2 * (i - 1))
  reaper.SetMediaTrackInfo_Value(track, "B_MAINSEND", 0) -- Heard only through the plugin from now on.
end

reaper.PreventUIRefresh(-1)
reaper.TrackList_AdjustWindows(false)
reaper.Undo_EndBlock("BG Vocal Lab: mix selected tracks", -1)
reaper.TrackFX_Show(mix, fx, 3)
