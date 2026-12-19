-- @description Éclat : descendre un son (varispeed) et reconstruire l'aigu perdu
-- @author Jannots1
-- @version 0.4
-- @noindex
-- @changelog 0.4 : moteur eclat.py v3 (aigu tiré du son descendu, ajouté seulement au-dessus du vrai contenu).
--   0.3 : couches séparées (son descendu + aigu seul, somme exacte) ; canaux calculés en parallèle.
--   0.2 : propose d'installer numpy/scipy/soundfile si Python ne les a pas.
--   0.1 : première version (interface simple, traitement hors ligne par eclat.py).
-- @about
--   Pour chaque item audio sélectionné :
--     1. demande les demi-tons (négatifs) et le réglage Éclat (0 à 100) ;
--     2. lance eclat.py (Python) en arrière-plan sur la partie du fichier jouée par l'item ;
--     3. importe le rendu sous la piste d'origine, à la même position. Avec « Couches séparées »,
--        deux pistes : le son descendu et l'aigu reconstruit seul. Faders à 0 dB, leur somme est
--        exactement le rendu ; le fader de l'aigu règle la quantité d'aigu sans recalcul.
--        L'item et le fichier d'origine ne sont pas modifiés.
--   Réglage Éclat : 0 = prolonge la pente naturelle du son descendu (gros objet),
--                   100 = garde la brillance de l'original.
--   Prérequis : Python 3 avec numpy, scipy et soundfile
--     (python3 -m pip install numpy scipy soundfile).
--   eclat.py est cherché à côté de ce script, puis dans ../eclat/ (dépôt sound-tools).
--   Ignorés pour l'instant : vitesse de lecture de la take, volume, fondus et FX de l'item
--   (c'est le fichier source brut qui est traité). Sources en section ou inversées :
--   faire d'abord « Glue ».

local TITRE = "Éclat"
local EXT = "Jannots1_Eclat"
local IS_WIN = reaper.GetOS():find("Win") ~= nil
local SEP = IS_WIN and "\\" or "/"
local DOSSIER = debug.getinfo(1, "S").source:match("@?(.*[/\\])") or ""

---------------------------------------------------------------------------
-- Outils
---------------------------------------------------------------------------
local function msg(t) reaper.ShowConsoleMsg("[Éclat] " .. t .. "\n") end

local function existe(p)
  local f = io.open(p, "rb")
  if f then f:close() return true end
  return false
end

local function lire(p)
  local f = io.open(p, "rb")
  if not f then return nil end
  local s = f:read("a"); f:close(); return s
end

local function q(s) return '"' .. s .. '"' end

local function trouver_eclat_py()
  local memo = reaper.GetExtState(EXT, "eclat_py")
  for _, p in ipairs({ DOSSIER .. "eclat.py", DOSSIER .. ".." .. SEP .. "eclat" .. SEP .. "eclat.py", memo }) do
    if p ~= "" and existe(p) then return p end
  end
  local ok, p = reaper.GetUserInputs(TITRE .. " : eclat.py introuvable", 1,
    "Chemin complet de eclat.py :,extrawidth=380", memo)
  if ok and existe(p) then reaper.SetExtState(EXT, "eclat_py", p, true) return p end
  if ok then reaper.MB("Fichier introuvable :\n" .. p, TITRE, 0) end
  return nil
end

local function pythons_candidats()
  if IS_WIN then return { "py", "python", "python3" } end
  return { "/opt/homebrew/bin/python3", "/usr/local/bin/python3", "/usr/bin/python3",
           "/Library/Frameworks/Python.framework/Versions/Current/bin/python3" }
end

-- Vérifie qu'un Python donné a numpy, scipy et soundfile. Renvoie true ou false, message.
local function tester_python(py)
  if not IS_WIN and py:sub(1, 1) == "/" and not existe(py) then return false, "introuvable" end
  local r = reaper.ExecProcess(q(py) .. ' -c "import numpy, scipy, soundfile; print(1)"', 20000)
  if not r then return false, "impossible de lancer ce programme" end
  local code, sortie = r:match("^(%-?%d+)\n?(.*)$")
  if code == "0" then return true end
  return false, (sortie and sortie ~= "" and sortie or r)
end

local function trouver_python(force)
  local memo = reaper.GetExtState(EXT, "python")
  if memo ~= "" and not force and reaper.GetExtState(EXT, "python_ok") == memo then return memo end
  local liste = {}
  if memo ~= "" then liste[#liste + 1] = memo end
  for _, p in ipairs(pythons_candidats()) do liste[#liste + 1] = p end
  for _, p in ipairs(liste) do
    if tester_python(p) then
      reaper.SetExtState(EXT, "python", p, true); reaper.SetExtState(EXT, "python_ok", p, true)
      return p
    end
  end
  -- Un Python qui marche mais sans les modules : proposer de les installer.
  for _, p in ipairs(liste) do
    if not (not IS_WIN and p:sub(1, 1) == "/" and not existe(p)) then
      local r0 = reaper.ExecProcess(q(p) .. ' -c "print(1)"', 20000)
      if r0 and r0:match("^0\n") then
        local rep = reaper.MB("Python trouvé :\n" .. p .. "\n\nmais il manque numpy, scipy ou soundfile.\n\n" ..
          "Les installer maintenant ? (une à quelques minutes ; REAPER reste figé pendant l'installation)",
          TITRE, 4)
        if rep ~= 6 then return nil end
        local out = reaper.ExecProcess(q(p) .. " -m pip install --user numpy scipy soundfile", 0) or ""
        local bon, err = tester_python(p)
        if bon then
          reaper.SetExtState(EXT, "python", p, true); reaper.SetExtState(EXT, "python_ok", p, true)
          reaper.MB("Modules installés. Éclat est prêt.", TITRE, 0)
          return p
        end
        msg("Installation des modules :\n" .. out)
        reaper.MB("L'installation n'a pas marché (détails dans la console).\n\nDans un terminal :\n  " ..
          p .. " -m pip install numpy scipy soundfile", TITRE, 0)
        return nil
      end
    end
  end
  local ok, p = reaper.GetUserInputs(TITRE .. " : Python", 1,
    "Python avec numpy/scipy/soundfile :,extrawidth=380", memo ~= "" and memo or liste[1])
  if not ok then return nil end
  local bon, err = tester_python(p)
  if bon then
    reaper.SetExtState(EXT, "python", p, true); reaper.SetExtState(EXT, "python_ok", p, true)
    return p
  end
  reaper.MB("Ce Python ne convient pas :\n" .. p .. "\n\n" .. tostring(err) ..
    "\n\nDans un terminal :\n  python3 -m pip install numpy scipy soundfile", TITRE, 0)
  return nil
end

---------------------------------------------------------------------------
-- Boîte de réglages
---------------------------------------------------------------------------
local function demander_reglages()
  local d_st = reaper.GetExtState(EXT, "demi_tons"); if d_st == "" then d_st = "-24" end
  local d_ec = reaper.GetExtState(EXT, "eclat"); if d_ec == "" then d_ec = "30" end
  local d_gr = reaper.GetExtState(EXT, "graine"); if d_gr == "" then d_gr = "0" end
  local d_co = reaper.GetExtState(EXT, "couches"); if d_co == "" then d_co = "o" end
  local ok, csv = reaper.GetUserInputs(TITRE, 5,
    "Demi-tons (négatif),Éclat 0 (naturel) à 100 (original),Variation (graine),Couches séparées ? (o/n),Changer de Python ? (o/n),extrawidth=120",
    d_st .. "," .. d_ec .. "," .. d_gr .. "," .. d_co .. ",n")
  if not ok then return nil end
  local s1, s2, s3, s5, s4 = csv:match("^([^,]*),([^,]*),([^,]*),([^,]*),([^,]*)$")
  local st, ec, gr = tonumber(s1), tonumber(s2), tonumber(s3)
  if not st or st >= 0 or st < -48 then reaper.MB("Demi-tons : un nombre négatif (de -1 à -48).", TITRE, 0) return nil end
  if not ec or ec < 0 or ec > 100 then reaper.MB("Éclat : un nombre de 0 à 100.", TITRE, 0) return nil end
  if not gr then gr = 0 end
  gr = math.floor(gr)
  reaper.SetExtState(EXT, "demi_tons", tostring(st), true)
  reaper.SetExtState(EXT, "eclat", tostring(ec), true)
  reaper.SetExtState(EXT, "graine", tostring(gr), true)
  local couches = (s5 or ""):lower():match("^[oy]") ~= nil
  reaper.SetExtState(EXT, "couches", couches and "o" or "n", true)
  return { demi_tons = st, eclat = ec, graine = gr, couches = couches,
           changer_python = (s4 or ""):lower():match("^[oy]") ~= nil }
end

---------------------------------------------------------------------------
-- Préparation des items
---------------------------------------------------------------------------
local function nom_court(n) return (n:gsub("[%-]", "m"):gsub("%.", "p")) end

local function chemin_sortie(fichier, r)
  local dossier = reaper.GetProjectPath()
  if dossier == "" then dossier = fichier:match("^(.*)[/\\]") or "." end
  reaper.RecursiveCreateDirectory(dossier, 0)
  local base = (fichier:match("([^/\\]+)$") or "son"):gsub("%.[^%.]*$", "")
  local stem = string.format("%s_eclat_%sst_e%d", base, nom_court(tostring(r.demi_tons)), math.floor(r.eclat + .5))
  local p, k = dossier .. SEP .. stem .. ".wav", 1
  while existe(p) do k = k + 1; p = dossier .. SEP .. stem .. "_" .. k .. ".wav" end
  return p
end

local function preparer(item, r, avert)
  local take = reaper.GetActiveTake(item)
  if not take or reaper.TakeIsMIDI(take) then return nil, "item sans take audio" end
  local src = reaper.GetMediaItemTake_Source(take)
  local fichier = reaper.GetMediaSourceFileName(src)
  if fichier == "" then
    return nil, "source en section, inversée ou sans fichier : faire d'abord « Glue »"
  end
  local vitesse = reaper.GetMediaItemTakeInfo_Value(take, "D_PLAYRATE")
  if math.abs(vitesse - 1) > 1e-6 then avert.vitesse = true end
  local debut = reaper.GetMediaItemTakeInfo_Value(take, "D_STARTOFFS")
  local duree = reaper.GetMediaItemInfo_Value(item, "D_LENGTH") * vitesse
  local long_src = reaper.GetMediaSourceLength(src)
  if debut < 0 then duree = duree + debut; debut = 0 end
  if debut + duree > long_src then duree = long_src - debut; avert.boucle = true end
  if duree < 0.05 then return nil, "extrait trop court" end
  local sortie = chemin_sortie(fichier, r)
  return {
    item = item, piste = reaper.GetMediaItem_Track(item),
    pos = reaper.GetMediaItemInfo_Value(item, "D_POSITION"),
    fichier = fichier, debut = debut, duree = duree, sortie = sortie, etat = sortie .. ".etat.txt",
  }
end

---------------------------------------------------------------------------
-- Import du rendu
---------------------------------------------------------------------------
local pistes_eclat = {}   -- piste d'origine -> { [role] = piste créée pendant cette exécution }

local function piste_pour(job, r, role, libelle, rang)
  pistes_eclat[job.piste] = pistes_eclat[job.piste] or {}
  local dest = pistes_eclat[job.piste][role]
  if dest and reaper.ValidatePtr2(0, dest, "MediaTrack*") then return dest end
  local idx = math.floor(reaper.GetMediaTrackInfo_Value(job.piste, "IP_TRACKNUMBER")) + rang - 1  -- sous l'origine
  reaper.InsertTrackAtIndex(idx, true)
  dest = reaper.GetTrack(0, idx)
  local _, nom = reaper.GetSetMediaTrackInfo_String(job.piste, "P_NAME", "", false)
  reaper.GetSetMediaTrackInfo_String(dest, "P_NAME", string.format("Éclat %g st · %d%s%s", r.demi_tons,
    math.floor(r.eclat + .5), libelle ~= "" and (" · " .. libelle) or "", nom ~= "" and (" · " .. nom) or ""), true)
  pistes_eclat[job.piste][role] = dest
  return dest
end

local function poser(dest, fichier, pos)
  local it = reaper.AddMediaItemToTrack(dest)
  local tk = reaper.AddTakeToMediaItem(it)
  local src = reaper.PCM_Source_CreateFromFile(fichier)
  reaper.SetMediaItemTake_Source(tk, src)
  reaper.SetMediaItemInfo_Value(it, "D_POSITION", pos)
  reaper.SetMediaItemInfo_Value(it, "D_LENGTH", (reaper.GetMediaSourceLength(src)))
  reaper.GetSetMediaItemTakeInfo_String(tk, "P_NAME", fichier:match("([^/\\]+)$"), true)
  if reaper.PCM_Source_BuildPeaks(src, 0) ~= 0 then
    local t0 = reaper.time_precise()
    while reaper.PCM_Source_BuildPeaks(src, 1) ~= 0 and reaper.time_precise() - t0 < 10 do end
    reaper.PCM_Source_BuildPeaks(src, 2)
  end
end

local function couches_de(sortie)
  local base = sortie:gsub("%.wav$", "")
  return base .. "_descendu.wav", base .. "_aigu.wav"
end

local function importer(job, r)
  reaper.Undo_BeginBlock()
  reaper.PreventUIRefresh(1)
  if r.couches then
    local fd, fa = couches_de(job.sortie)
    poser(piste_pour(job, r, "descendu", "descendu", 1), fd, job.pos)
    poser(piste_pour(job, r, "aigu", "aigu (fader = quantité)", 2), fa, job.pos)
  else
    poser(piste_pour(job, r, "rendu", "", 1), job.sortie, job.pos)
  end
  reaper.PreventUIRefresh(-1)
  reaper.UpdateArrange()
  reaper.Undo_EndBlock("Éclat : importer le rendu", -1)
end

---------------------------------------------------------------------------
-- Fenêtre de suivi (gfx, sans extension)
---------------------------------------------------------------------------
local W, H = 460, 110
local function dessiner(l1, l2, l3)
  gfx.set(0.13, 0.13, 0.14); gfx.rect(0, 0, gfx.w, gfx.h, 1)
  gfx.setfont(1, "Arial", 16); gfx.set(0.92, 0.92, 0.92)
  gfx.x, gfx.y = 14, 12; gfx.drawstr(l1 or "")
  gfx.setfont(1, "Arial", 14); gfx.set(0.7, 0.7, 0.72)
  gfx.x, gfx.y = 14, 40; gfx.drawstr(l2 or "")
  gfx.x, gfx.y = 14, 64; gfx.drawstr(l3 or "")
  gfx.set(0.5, 0.5, 0.52); gfx.x, gfx.y = 14, H - 22
  gfx.drawstr("Échap : arrêter d'attendre (le calcul en cours se termine seul)")
  gfx.update()
end

---------------------------------------------------------------------------
-- Boucle principale : un item à la fois, en arrière-plan
---------------------------------------------------------------------------
local function lancer(job, r, py, script_py)
  os.remove(job.etat)
  local cmd = table.concat({ q(py), q(script_py), q(job.fichier), q(job.sortie),
    "--demi-tons", tostring(r.demi_tons), "--eclat", tostring(r.eclat), "--graine", tostring(r.graine),
    "--debut", string.format("%.6f", job.debut), "--duree", string.format("%.6f", job.duree),
    "--etat", q(job.etat), r.couches and "--couches" or "" }, " ")
  reaper.ExecProcess(cmd, IS_WIN and -2 or -1)   -- sans attendre ; -2 = fenêtre réduite sous Windows
  job.t0 = reaper.time_precise()
end

local function principal()
  local n = reaper.CountSelectedMediaItems(0)
  if n == 0 then reaper.MB("Sélectionnez au moins un item audio.", TITRE, 0) return end
  local r = demander_reglages(); if not r then return end
  local script_py = trouver_eclat_py(); if not script_py then return end
  local py = trouver_python(r.changer_python); if not py then return end

  local items, jobs, refus, avert = {}, {}, {}, {}
  for i = 0, n - 1 do items[#items + 1] = reaper.GetSelectedMediaItem(0, i) end
  for i, it in ipairs(items) do
    local job, err = preparer(it, r, avert)
    if job then jobs[#jobs + 1] = job else refus[#refus + 1] = "item " .. i .. " : " .. err end
  end
  if #refus > 0 then msg("Ignorés :\n  " .. table.concat(refus, "\n  ")) end
  if avert.vitesse then msg("Attention : la vitesse de lecture des takes est ignorée (Éclat applique sa propre descente).") end
  if avert.boucle then msg("Attention : items en boucle : seul le premier passage du fichier est traité.") end
  if #jobs == 0 then reaper.MB("Aucun item utilisable (voir la console).", TITRE, 0) return end

  gfx.init(TITRE, W, H)
  local k, faits, erreurs = 1, 0, {}
  lancer(jobs[1], r, py, script_py)

  local function boucle()
    local touche = gfx.getchar()
    if touche == 27 or touche == -1 then
      msg("Attente arrêtée. Rendus éventuels non importés : voir le dossier du projet.")
      gfx.quit(); return
    end
    local job = jobs[k]
    local s = lire(job.etat)
    local ecoule = reaper.time_precise() - job.t0
    local fini = false
    if not s then
      if ecoule > 20 then
        erreurs[#erreurs + 1] = "Python n'a pas démarré (vérifiez le chemin : relancez avec « Changer de Python ? » = o)"
        fini = true
      end
    elseif s:match("^ok") then
      local fd, fa = couches_de(job.sortie)
      if existe(job.sortie) and (not r.couches or (existe(fd) and existe(fa))) then importer(job, r); faits = faits + 1
      else erreurs[#erreurs + 1] = "rendu introuvable : " .. job.sortie end
      msg((s:match("^ok\n(.*)") or "") .. "\n  -> " .. job.sortie)
      fini = true
    elseif s:match("^erreur") then
      erreurs[#erreurs + 1] = (s:match("^erreur\n(.*)") or s)
      fini = true
    end
    if fini then
      os.remove(job.etat)
      k = k + 1
      if k > #jobs then
        gfx.quit()
        if #erreurs > 0 then
          msg("Erreurs :\n" .. table.concat(erreurs, "\n---\n"))
          reaper.MB(string.format("%d rendu(s) importé(s), %d erreur(s) : voir la console.", faits, #erreurs), TITRE, 0)
        end
        return
      end
      lancer(jobs[k], r, py, script_py)
      job = jobs[k]
    end
    local etape = s and s:match("^encours\n(.*)") or "démarrage de Python"
    dessiner(string.format("Item %d / %d  ·  %g demi-tons  ·  Éclat %g", k, #jobs, r.demi_tons, r.eclat),
      string.format("%s  ·  %d s", etape, math.floor(reaper.time_precise() - job.t0)),
      (job.fichier:match("([^/\\]+)$") or ""))
    reaper.defer(boucle)
  end
  boucle()
end

principal()
