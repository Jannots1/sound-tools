-- @description SoundRef: import reference video on VIDEO track
-- @author Jannots1
-- @version 1.0
-- @changelog Première version
-- @about
--   Pose une vidéo de référence sur la piste « VIDEO » du projet actif, à 0 s,
--   puis enregistre le projet. Piste créée (en haut) si elle n'existe pas.
--
--   Mode automatique (lancé par sound_ref_capture.py) : lit le fichier de
--   consigne « <projet>.import.txt » placé à côté du .RPP :
--       VIDEO=D:\...\clip.mp4
--       TRACK=VIDEO
--       POSITION=0
--   Le fichier est supprimé une fois l'import réussi (pas de double import).
--
--   Mode manuel (lancé depuis la liste d'actions, sans consigne) : demande la
--   vidéo à importer via une boîte de dialogue.
--   Aucune extension requise (API REAPER de base).

local DEFAULT_TRACK = "VIDEO"
local WAIT_PROJECT_S = 5.0   -- temps max d'attente du chargement du projet

local function log(msg)
  reaper.ShowConsoleMsg("[Import vidéo] " .. tostring(msg) .. "\n")
end

-- Lit le fichier de consigne key=value. Renvoie une table ou nil.
local function read_request(path)
  local f = io.open(path, "r")
  if not f then return nil end
  local req = {}
  for line in f:lines() do
    line = line:gsub("^\239\187\191", "")            -- retire un éventuel BOM UTF-8
    local k, v = line:match("^%s*([%w_]+)%s*=%s*(.-)%s*$")
    if k then req[k:upper()] = v end
  end
  f:close()
  return req
end

-- Cherche une piste par nom (insensible à la casse). Renvoie la piste ou nil.
local function find_track(proj, name)
  local wanted = name:upper()
  for i = 0, reaper.CountTracks(proj) - 1 do
    local tr = reaper.GetTrack(proj, i)
    local _, tr_name = reaper.GetTrackName(tr)
    if tr_name:upper() == wanted then return tr end
  end
  return nil
end

-- Crée la piste en première position (la piste vidéo est en haut par convention REAPER).
local function create_track(proj, name)
  reaper.InsertTrackAtIndex(0, true)
  local tr = reaper.GetTrack(proj, 0)
  reaper.GetSetMediaTrackInfo_String(tr, "P_NAME", name, true)
  log("Piste « " .. name .. " » absente de la template : créée en haut du projet.")
  return tr
end

-- Insère le média sur la piste à la position donnée. Renvoie l'item ou nil, erreur.
local function insert_media(track, path, pos)
  local src = reaper.PCM_Source_CreateFromFile(path)
  if not src then return nil, "REAPER ne sait pas lire ce fichier : " .. path end
  local len = reaper.GetMediaSourceLength(src)
  if not len or len <= 0 then
    return nil, "Durée nulle ou illisible (codec non supporté ? préférer MP4/H.264) : " .. path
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

local function run(proj, projfn)
  -- Consigne : même chemin que le .RPP, extension .import.txt
  local req_path = projfn:gsub("%.[Rr][Pp][Pp]$", "") .. ".import.txt"
  local req = read_request(req_path)
  local video, track_name, pos

  if req and req.VIDEO and req.VIDEO ~= "" then
    video = req.VIDEO
    track_name = (req.TRACK and req.TRACK ~= "") and req.TRACK or DEFAULT_TRACK
    pos = tonumber(req.POSITION) or 0
    log("Consigne trouvée : " .. req_path)
  else
    -- Mode manuel
    local ok, f = reaper.GetUserFileNameForRead("", "Vidéo de référence à importer", "mp4")
    if not ok or f == "" then return end
    video, track_name, pos = f, DEFAULT_TRACK, 0
  end

  if not reaper.file_exists(video) then
    reaper.MB("Fichier vidéo introuvable :\n" .. video, "Import vidéo", 0)
    return
  end

  reaper.Undo_BeginBlock()
  reaper.PreventUIRefresh(1)

  local track = find_track(proj, track_name) or create_track(proj, track_name)
  local item, err = insert_media(track, video, pos)

  reaper.PreventUIRefresh(-1)
  reaper.TrackList_AdjustWindows(false)
  reaper.UpdateArrange()
  reaper.Undo_EndBlock("Import vidéo de référence sur « " .. track_name .. " »", -1)

  if not item then
    reaper.MB(err, "Import vidéo", 0)
    return
  end

  reaper.SetEditCurPos(0, true, false)
  log("Vidéo posée sur « " .. track_name .. " » à " .. pos .. " s : " .. video)

  if projfn ~= "" then
    reaper.Main_SaveProject(proj, false)
    log("Projet enregistré : " .. projfn)
  end
  if req then os.remove(req_path) end       -- consigne consommée
end

-- Attend que le projet passé en ligne de commande soit chargé (fichier .RPP connu).
local t0 = reaper.time_precise()
local function wait_project()
  local proj, projfn = reaper.EnumProjects(-1)
  projfn = projfn or ""
  local ready = projfn ~= "" and reaper.file_exists((projfn:gsub("%.[Rr][Pp][Pp]$", "")) .. ".import.txt")
  if ready or reaper.time_precise() - t0 > WAIT_PROJECT_S then
    run(proj, projfn)
  else
    reaper.defer(wait_project)
  end
end

wait_project()
