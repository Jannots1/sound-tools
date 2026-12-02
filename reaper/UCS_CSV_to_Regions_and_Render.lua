-- @description UCS : CSV -> noms de régions + rendu WAV avec métadonnées (iXML USER / BWF / INFO)
-- @version 1.0
-- @about
--   1. Lit un CSV UCS (séparateur ; , ou tabulation détecté automatiquement).
--   2. Associe chaque ligne à une région :
--        - par NOM si toutes les lignes correspondent déjà à des régions existantes,
--        - sinon par ORDRE (1re ligne = 1re région sur la timeline) et renomme les régions.
--   3. (Optionnel) Rend chaque région une par une, avec ses propres métadonnées embarquées.
--   Les réglages de rendu (format WAV, dossier, tail...) sont ceux de ton dernier rendu :
--   règle-les une fois dans File > Render. Le script restaure tes réglages à la fin.

local proj = 0
local SCRIPT_NAME = "UCS CSV -> Régions"

------------------------------------------------------------
-- Utilitaires
------------------------------------------------------------
local function log(s) reaper.ShowConsoleMsg(tostring(s) .. "\n") end

local function trim(s) return (s or ""):match("^%s*(.-)%s*$") end

local function norm_header(h)
  return trim(h):lower():gsub("[%s_%-]", "")
end

local function sanitize_filename(s)
  s = trim(s):gsub("%.[wW][aA][vV]$", "")
  return (s:gsub('[\\/:%*%?"<>|]', ""))
end

------------------------------------------------------------
-- Lecture CSV (gère guillemets, ; , tabulation, BOM UTF-8)
------------------------------------------------------------
local function detect_sep(line)
  local _, c = line:gsub(",", "")
  local _, s = line:gsub(";", "")
  local _, t = line:gsub("\t", "")
  if t > c and t > s then return "\t" end
  if s >= c then return ";" end
  return ","
end

local function parse_csv(text)
  text = text:gsub("^\239\187\191", "")
  text = text:gsub("\r\n", "\n")
  text = text:gsub("\r", "\n")
  local sep = detect_sep(text:match("([^\n]*)") or "")
  local rows, row, field = {}, {}, {}
  local i, n, inq = 1, #text, false
  while i <= n do
    local ch = text:sub(i, i)
    if inq then
      if ch == '"' then
        if text:sub(i + 1, i + 1) == '"' then field[#field + 1] = '"'; i = i + 1
        else inq = false end
      else
        field[#field + 1] = ch
      end
    else
      if ch == '"' then inq = true
      elseif ch == sep then row[#row + 1] = table.concat(field); field = {}
      elseif ch == "\n" then
        row[#row + 1] = table.concat(field); field = {}
        rows[#rows + 1] = row; row = {}
      else
        field[#field + 1] = ch
      end
    end
    i = i + 1
  end
  if #field > 0 or #row > 0 then row[#row + 1] = table.concat(field); rows[#rows + 1] = row end
  return rows
end

-- Colonnes reconnues (en-tête normalisé -> clé interne)
local HEADER_ALIASES = {
  filename = "filename", file = "filename", nom = "filename",
  category = "category", subcategory = "subcategory", catid = "catid",
  fxname = "fxname", description = "description", keywords = "keywords",
  notes = "notes", location = "location", microphone = "microphone", mic = "microphone",
  perspective = "perspective", micperspective = "perspective",
  library = "library", designer = "designer", creator = "designer",
  date = "date",
}

local function load_entries(path)
  local f = io.open(path, "rb")
  if not f then return nil, "Impossible d'ouvrir le fichier." end
  local text = f:read("*a"); f:close()
  local rows = parse_csv(text)
  if #rows < 2 then return nil, "CSV vide ou sans ligne de données." end

  local cols = {}
  for ci, h in ipairs(rows[1]) do
    local key = HEADER_ALIASES[norm_header(h)]
    if key then cols[ci] = key end
  end

  local entries = {}
  for ri = 2, #rows do
    local e, empty = {}, true
    for ci, key in pairs(cols) do
      local v = trim(rows[ri][ci])
      if v ~= "" then e[key] = v; empty = false end
    end
    if not empty then
      if not e.filename and e.catid and e.fxname then e.filename = e.catid .. "_" .. e.fxname end
      if not e.filename then return nil, ("Ligne %d : ni Filename, ni CatID + FXName."):format(ri) end
      e.filename = sanitize_filename(e.filename)
      if not e.catid then e.catid = e.filename:match("^([^_%-]+)") end
      entries[#entries + 1] = e
    end
  end
  return entries
end

------------------------------------------------------------
-- Régions
------------------------------------------------------------
local function get_regions()
  local regs = {}
  local _, nm, nr = reaper.CountProjectMarkers(proj)
  for i = 0, nm + nr - 1 do
    local _, isrgn, pos, rend, name, idx, color = reaper.EnumProjectMarkers3(proj, i)
    if isrgn then regs[#regs + 1] = { pos = pos, rend = rend, name = name, idx = idx, color = color } end
  end
  table.sort(regs, function(a, b) return a.pos < b.pos end)
  return regs
end

local function match_by_name(entries, regs)
  local byname = {}
  for _, r in ipairs(regs) do byname[r.name] = r end
  local pairs_ = {}
  for i, e in ipairs(entries) do
    local r = byname[e.filename]
    if not r then return nil end
    pairs_[i] = r
  end
  return pairs_
end

------------------------------------------------------------
-- Métadonnées
------------------------------------------------------------
local function build_metadata(e)
  local m = {}
  local function add(k, v) if v and v ~= "" then m[#m + 1] = { k, v } end end
  -- iXML USER (champs lus par Soundminer)
  add("IXML:USER:CATEGORY", e.category)
  add("IXML:USER:SUBCATEGORY", e.subcategory)
  add("IXML:USER:CATID", e.catid)
  if e.category and e.subcategory then add("IXML:USER:CATEGORYFULL", e.category .. "-" .. e.subcategory) end
  add("IXML:USER:FXNAME", e.fxname)
  add("IXML:USER:DESCRIPTION", e.description)
  add("IXML:USER:KEYWORDS", e.keywords)
  add("IXML:USER:NOTES", e.notes)
  add("IXML:USER:LOCATION", e.location)
  add("IXML:USER:MICROPHONE", e.microphone)
  add("IXML:USER:MICPERSPECTIVE", e.perspective)
  add("IXML:USER:LIBRARY", e.library)
  add("IXML:USER:DESIGNER", e.designer)
  -- BWF (bext) : Description limitée à 256 caractères
  if e.description then add("BWF:Description", e.description:sub(1, 256)) end
  add("BWF:Originator", e.designer)
  if e.date and e.date:match("^%d%d%d%d%-%d%d%-%d%d$") then add("BWF:OriginationDate", e.date) end
  -- RIFF INFO
  add("INFO:INAM", e.fxname or e.filename)
  add("INFO:ICMT", e.description)
  add("INFO:IKEY", e.keywords)
  add("INFO:IART", e.designer)
  return m
end

local ALL_KEYS = {
  "IXML:USER:CATEGORY", "IXML:USER:SUBCATEGORY", "IXML:USER:CATID", "IXML:USER:CATEGORYFULL",
  "IXML:USER:FXNAME", "IXML:USER:DESCRIPTION", "IXML:USER:KEYWORDS", "IXML:USER:NOTES",
  "IXML:USER:LOCATION", "IXML:USER:MICROPHONE", "IXML:USER:MICPERSPECTIVE", "IXML:USER:LIBRARY",
  "IXML:USER:DESIGNER", "BWF:Description", "BWF:Originator", "BWF:OriginationDate",
  "INFO:INAM", "INFO:ICMT", "INFO:IKEY", "INFO:IART",
}

local function get_meta(k)
  local _, v = reaper.GetSetProjectInfo_String(proj, "RENDER_METADATA", k, false)
  return v or ""
end

local function set_meta(k, v)
  return reaper.GetSetProjectInfo_String(proj, "RENDER_METADATA", k .. "|" .. (v or ""), true)
end

------------------------------------------------------------
-- Rendu
------------------------------------------------------------
local ACTION_RENDER_AUTOCLOSE = 42230 -- File: Render project, using the most recent render settings, auto-close render dialog

local function render_all(entries, regs)
  local saved = {
    bounds   = reaper.GetSetProjectInfo(proj, "RENDER_BOUNDSFLAG", 0, false),
    startpos = reaper.GetSetProjectInfo(proj, "RENDER_STARTPOS", 0, false),
    endpos   = reaper.GetSetProjectInfo(proj, "RENDER_ENDPOS", 0, false),
    settings = reaper.GetSetProjectInfo(proj, "RENDER_SETTINGS", 0, false),
    meta     = {},
  }
  local _, savedPattern = reaper.GetSetProjectInfo_String(proj, "RENDER_PATTERN", "", false)
  for _, k in ipairs(ALL_KEYS) do saved.meta[k] = get_meta(k) end

  -- Mix master uniquement (pas de stems / matrice / items), métadonnées embarquées (&512)
  local s = math.floor(saved.settings)
  s = s & ~(1 | 2 | 8 | 32 | 64 | 128 | 4096)
  s = s | 512
  reaper.GetSetProjectInfo(proj, "RENDER_SETTINGS", s, true)
  reaper.GetSetProjectInfo(proj, "RENDER_BOUNDSFLAG", 0, true) -- bornes personnalisées

  local failed = {}
  for i, e in ipairs(entries) do
    local r = regs[i]
    for _, k in ipairs(ALL_KEYS) do set_meta(k, "") end
    for _, kv in ipairs(build_metadata(e)) do
      if not set_meta(kv[1], kv[2]) then failed[kv[1]] = true end
    end
    reaper.GetSetProjectInfo(proj, "RENDER_STARTPOS", r.pos, true)
    reaper.GetSetProjectInfo(proj, "RENDER_ENDPOS", r.rend, true)
    reaper.GetSetProjectInfo_String(proj, "RENDER_PATTERN", e.filename, true)
    log(("Rendu %d/%d : %s"):format(i, #entries, e.filename))
    reaper.Main_OnCommand(ACTION_RENDER_AUTOCLOSE, 0)
  end

  -- Restauration des réglages
  reaper.GetSetProjectInfo(proj, "RENDER_SETTINGS", saved.settings, true)
  reaper.GetSetProjectInfo(proj, "RENDER_BOUNDSFLAG", saved.bounds, true)
  reaper.GetSetProjectInfo(proj, "RENDER_STARTPOS", saved.startpos, true)
  reaper.GetSetProjectInfo(proj, "RENDER_ENDPOS", saved.endpos, true)
  reaper.GetSetProjectInfo_String(proj, "RENDER_PATTERN", savedPattern or "", true)
  for k, v in pairs(saved.meta) do set_meta(k, v) end

  for k in pairs(failed) do log("ATTENTION : champ de métadonnée refusé par REAPER : " .. k) end
end

------------------------------------------------------------
-- Main
------------------------------------------------------------
local function main()
  reaper.ClearConsole()
  local ok, path = reaper.GetUserFileNameForRead("", "Choisir le CSV UCS", "csv")
  if not ok then return end

  local entries, err = load_entries(path)
  if not entries then reaper.MB(err, SCRIPT_NAME, 0); return end

  local regs = get_regions()
  if #regs == 0 then reaper.MB("Aucune région dans le projet.", SCRIPT_NAME, 0); return end

  local matched = match_by_name(entries, regs)
  local renamed = false

  if not matched then
    if #entries ~= #regs then
      local r = reaper.MB(("Le CSV contient %d ligne(s) et le projet %d région(s).\n" ..
        "Les régions seront associées dans l'ordre de la timeline (les surplus sont ignorés).\n\nContinuer ?")
        :format(#entries, #regs), SCRIPT_NAME, 1)
      if r ~= 1 then return end
    end
    local n = math.min(#entries, #regs)
    while #entries > n do table.remove(entries) end
    matched = {}
    reaper.Undo_BeginBlock2(proj)
    for i = 1, n do
      local r = regs[i]
      log(("Région %d : \"%s\"  ->  \"%s\""):format(r.idx, r.name, entries[i].filename))
      reaper.SetProjectMarker4(proj, r.idx, true, r.pos, r.rend, entries[i].filename, 0, 0) -- couleur 0 = inchangée
      r.name = entries[i].filename
      matched[i] = r
    end
    reaper.Undo_EndBlock2(proj, "UCS : renommer les régions depuis le CSV", -1)
    renamed = true
  else
    log(("Toutes les lignes du CSV correspondent à des régions existantes (%d)."):format(#entries))
  end

  local _, rdir = reaper.GetSetProjectInfo_String(proj, "RENDER_FILE", "", false)
  if rdir == "" then rdir = "(dossier du projet)" end
  local q = reaper.MB(((renamed and "Régions renommées.\n\n" or "") ..
    "Rendre maintenant %d fichier(s) avec leurs métadonnées ?\n\nDossier : %s\n" ..
    "Format : celui de ton dernier rendu (vérifie qu'il est en WAV).")
    :format(#entries, rdir), SCRIPT_NAME, 4)
  if q == 6 then
    render_all(entries, matched)
    reaper.MB("Rendu terminé. Détails dans la console.", SCRIPT_NAME, 0)
  end
end

main()
