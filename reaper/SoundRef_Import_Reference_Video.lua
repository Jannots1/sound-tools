-- @description SoundRef: import reference video on VIDEO track
-- @author Jannots1
-- @version 1.4
-- @changelog
--   1.4: Easy install: SoundRef_Capture.exe (no Python needed), "SoundRef: Start capture"
--        REAPER action, no pip package (built-in OBS client), OBS WebSocket settings read
--        from OBS itself (with an "Enable WebSocket in OBS" button), reaper.exe, projects
--        folder and obs64.exe detected. Log in %APPDATA%\SoundRefCapture\soundref.log.
--   1.3: Settings… button in the capture start window (changes apply right away).
--   1.2: Also installs the SoundRef capture tool next to this script (Python start and REC
--        windows, settings window, SoundRef_Capture.bat launcher for a Stream Deck).
--   1.1: New project support (saves it under the requested name). Empty track name = VIDEO.
--        Import request moved to %APPDATA%\SoundRefCapture\pending_import.txt. English text.
--   1.0: Initial release.
-- @provides
--   [nomain] ../sound-ref-capture/sound_ref_capture.py > sound_ref_capture.py
--   [nomain] ../sound-ref-capture/setup_gui.py > setup_gui.py
--   [nomain] ../sound-ref-capture/capture_ui.py > capture_ui.py
--   [nomain] ../sound-ref-capture/obs_client.py > obs_client.py
--   [nomain] ../sound-ref-capture/SoundRef_Capture.bat > SoundRef_Capture.bat
--   [nomain] SoundRef_Capture.exe https://github.com/Jannots1/sound-tools/releases/download/soundref-1.4/SoundRef_Capture.exe
--   [main] SoundRef_Start_Capture.lua
-- @about
--   Puts a reference video on the "VIDEO" track of the active project, at 0 s,
--   then saves the project. The track is created at the top if it does not exist.
--
--   Automatic mode (started by sound_ref_capture.py): reads the import request
--   %APPDATA%\SoundRefCapture\pending_import.txt:
--       PROJECT=D:\...\Object\Object.RPP
--       NEW_PROJECT=0|1      (1 = untitled new project, saved as PROJECT)
--       VIDEO=D:\...\clip.mp4
--       TRACK=VIDEO
--       POSITION=0
--       CREATED=<unix time>
--   The request is deleted once used. Requests older than 5 minutes are ignored.
--
--   Manual mode (run from the action list, no request): asks for the video file.
--   No extension required (core REAPER API).

local DEFAULT_TRACK = "VIDEO"
local WAIT_PROJECT_S = 10.0     -- max wait for the project to be loaded
local REQUEST_MAX_AGE_S = 300   -- older requests are ignored (left over from a failed run)

local function log(msg)
  reaper.ShowConsoleMsg("[Import video] " .. tostring(msg) .. "\n")
end

local function request_path()
  local appdata = os.getenv("APPDATA")
  if not appdata or appdata == "" then return nil end
  return appdata .. "\\SoundRefCapture\\pending_import.txt"
end

-- Reads the key=value request file. Returns a table or nil.
local function read_request(path)
  if not path then return nil end
  local f = io.open(path, "r")
  if not f then return nil end
  local req = {}
  for line in f:lines() do
    line = line:gsub("^\239\187\191", "")            -- strip a UTF-8 BOM
    local k, v = line:match("^%s*([%w_]+)%s*=%s*(.-)%s*$")
    if k then req[k:upper()] = v end
  end
  f:close()
  return req
end

-- Normalises a path for comparison (case, slashes).
local function norm(p)
  return ((p or ""):gsub("/", "\\"):lower())
end

-- Finds a track by name (case-insensitive). Returns the track or nil.
local function find_track(proj, name)
  local wanted = name:upper()
  for i = 0, reaper.CountTracks(proj) - 1 do
    local tr = reaper.GetTrack(proj, i)
    local _, tr_name = reaper.GetTrackName(tr)
    if tr_name:upper() == wanted then return tr end
  end
  return nil
end

-- Creates the track at the top (REAPER convention for the video track).
local function create_track(proj, name)
  reaper.InsertTrackAtIndex(0, true)
  local tr = reaper.GetTrack(proj, 0)
  reaper.GetSetMediaTrackInfo_String(tr, "P_NAME", name, true)
  log("Track '" .. name .. "' not found: created at the top of the project.")
  return tr
end

-- Inserts the media on the track at the given position. Returns the item, or nil and an error.
local function insert_media(track, path, pos)
  local src = reaper.PCM_Source_CreateFromFile(path)
  if not src then return nil, "REAPER cannot read this file: " .. path end
  local len = reaper.GetMediaSourceLength(src)
  if not len or len <= 0 then
    return nil, "Zero or unreadable length (unsupported codec? prefer MP4/H.264): " .. path
  end

  local item = reaper.AddMediaItemToTrack(track)
  local take = reaper.AddTakeToMediaItem(item)
  reaper.SetMediaItemTake_Source(take, src)
  reaper.SetMediaItemInfo_Value(item, "D_POSITION", pos)
  reaper.SetMediaItemInfo_Value(item, "D_LENGTH", len)
  local file_name = path:match("([^\\/]+)$") or path
  reaper.GetSetMediaItemTakeInfo_String(take, "P_NAME", file_name, true)
  reaper.UpdateItemInProject(item)
  return item
end

-- Imports the video and saves. req = request table, or nil in manual mode.
local function run(proj, projfn, req, req_file)
  local video, track_name, pos

  if req then
    video = req.VIDEO
    track_name = req.TRACK
    pos = tonumber(req.POSITION) or 0
    log("Import request: " .. req_file)
  else
    local ok, f = reaper.GetUserFileNameForRead("", "Reference video to import", "mp4")
    if not ok or f == "" then return end
    video, pos = f, 0
  end
  if not track_name or track_name == "" then track_name = DEFAULT_TRACK end

  if not reaper.file_exists(video) then
    reaper.MB("Video file not found:\n" .. video, "Import video", 0)
    return
  end

  reaper.Undo_BeginBlock()
  reaper.PreventUIRefresh(1)

  local track = find_track(proj, track_name) or create_track(proj, track_name)
  local item, err = insert_media(track, video, pos)

  reaper.PreventUIRefresh(-1)
  reaper.TrackList_AdjustWindows(false)
  reaper.UpdateArrange()
  reaper.Undo_EndBlock("Import reference video on '" .. track_name .. "'", -1)

  if not item then
    reaper.MB(err, "Import video", 0)
    return
  end

  reaper.SetEditCurPos(0, true, false)
  log("Video placed on '" .. track_name .. "' at " .. pos .. " s: " .. video)

  if req and req.NEW_PROJECT == "1" then
    -- New project: save it under the requested name (&8 = becomes the project's file name).
    reaper.Main_SaveProjectEx(proj, req.PROJECT, 8)
    log("New project saved: " .. req.PROJECT)
  elseif projfn ~= "" then
    reaper.Main_SaveProject(proj, false)
    log("Project saved: " .. projfn)
  end
  if req then os.remove(req_file) end       -- request used
end

-- Entry point: read the request, then wait for the right project to be active.
local req_file = request_path()
local req = read_request(req_file)

if req then
  local created = tonumber(req.CREATED) or 0
  if os.time() - created > REQUEST_MAX_AGE_S or not req.VIDEO or req.VIDEO == "" then
    log("Ignoring an old or incomplete import request: " .. req_file)
    os.remove(req_file)
    req = nil
  end
end

if not req then
  local proj, projfn = reaper.EnumProjects(-1)
  run(proj, projfn or "", nil, nil)
else
  local t0 = reaper.time_precise()
  local function wait_project()
    local proj, projfn = reaper.EnumProjects(-1)
    projfn = projfn or ""
    local ready
    if req.NEW_PROJECT == "1" then
      ready = projfn == ""                          -- untitled new project
    else
      ready = norm(projfn) == norm(req.PROJECT)     -- the copied template is loaded
    end
    if ready then
      run(proj, projfn, req, req_file)
    elseif reaper.time_precise() - t0 > WAIT_PROJECT_S then
      reaper.MB("The project was not loaded in time:\n" .. (req.PROJECT or "?") ..
                "\n\nOpen it and run this action again within 5 minutes.", "Import video", 0)
    else
      reaper.defer(wait_project)
    end
  end
  wait_project()
end
