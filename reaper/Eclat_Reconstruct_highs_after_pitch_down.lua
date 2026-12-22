-- @description Éclat: pitch a sound down (varispeed) and rebuild the lost high end
-- @author Jannots1
-- @version 0.7
-- @changelog 0.7: Slope field (wide / last: natural slope measured on the last octave only, darker on sounds
--   whose spectrum keeps steepening, e.g. leaves, water).
--   0.6: Material field (body / harmonic: highs transposed by octaves, for pitched sounds).
--   0.5: English interface; engine eclat.py with English options; optional junction EQ.
--   0.4: engine eclat.py v3 (highs taken from the pitched-down sound, added only above the real content).
--   0.3: separate layers (pitched-down sound + highs only, exact sum); channels processed in parallel.
--   0.2: offers to install numpy/scipy/soundfile when Python lacks them.
--   0.1: first version (simple dialog, offline processing by eclat.py).
-- @about
--   For each selected audio item:
--     1. asks for the semitones (negative) and the Éclat setting (0 to 100);
--     2. runs eclat.py (Python) in the background on the part of the file the item plays;
--     3. imports the render under the source track, at the same position. With "Separate layers",
--        two tracks: the pitched-down sound and the rebuilt highs alone. Faders at 0 dB, their sum is
--        exactly the render; the highs fader sets the amount of highs without reprocessing.
--        The source item and file are not modified.
--   Éclat setting: 0 = follows the natural slope of the pitched-down sound (big object),
--                  100 = keeps the brightness of the original.
--   Junction EQ (test): smooths the join between the real content and the rebuilt highs.
--   Material: body (default) or harmonic (test: keeps harmonics in tune on pitched sounds).
--   Slope: wide (default) or last (test: slope of the last octave only, less bright on leaves, water...).
--   Requires Python 3 with numpy, scipy and soundfile
--     (python3 -m pip install numpy scipy soundfile).
--   eclat.py is looked for next to this script, then in ../eclat/ (sound-tools repository).
--   Ignored for now: take playback rate, volume, fades and item FX
--   (the raw source file is processed). Section or reversed sources: glue them first.

local TITLE = "Éclat"
local EXT = "Jannots1_Eclat"
local IS_WIN = reaper.GetOS():find("Win") ~= nil
local SEP = IS_WIN and "\\" or "/"
local FOLDER = debug.getinfo(1, "S").source:match("@?(.*[/\\])") or ""

---------------------------------------------------------------------------
-- Helpers
---------------------------------------------------------------------------
local function msg(t) reaper.ShowConsoleMsg("[Éclat] " .. t .. "\n") end

local function exists(p)
  local f = io.open(p, "rb")
  if f then f:close() return true end
  return false
end

local function read(p)
  local f = io.open(p, "rb")
  if not f then return nil end
  local s = f:read("a"); f:close(); return s
end

local function q(s) return '"' .. s .. '"' end

local function find_eclat_py()
  local saved = reaper.GetExtState(EXT, "eclat_py")
  for _, p in ipairs({ FOLDER .. "eclat.py", FOLDER .. ".." .. SEP .. "eclat" .. SEP .. "eclat.py", saved }) do
    if p ~= "" and exists(p) then return p end
  end
  local ok, p = reaper.GetUserInputs(TITLE .. ": eclat.py not found", 1,
    "Full path of eclat.py:,extrawidth=380", saved)
  if ok and exists(p) then reaper.SetExtState(EXT, "eclat_py", p, true) return p end
  if ok then reaper.MB("File not found:\n" .. p, TITLE, 0) end
  return nil
end

local function python_candidates()
  if IS_WIN then return { "py", "python", "python3" } end
  return { "/opt/homebrew/bin/python3", "/usr/local/bin/python3", "/usr/bin/python3",
           "/Library/Frameworks/Python.framework/Versions/Current/bin/python3" }
end

-- Checks that a given Python has numpy, scipy and soundfile. Returns true, or false and a message.
local function test_python(py)
  if not IS_WIN and py:sub(1, 1) == "/" and not exists(py) then return false, "not found" end
  local r = reaper.ExecProcess(q(py) .. ' -c "import numpy, scipy, soundfile; print(1)"', 20000)
  if not r then return false, "this program could not be started" end
  local code, out = r:match("^(%-?%d+)\n?(.*)$")
  if code == "0" then return true end
  return false, (out and out ~= "" and out or r)
end

local function remember_python(p)
  reaper.SetExtState(EXT, "python", p, true); reaper.SetExtState(EXT, "python_ok", p, true)
end

local function find_python(force)
  local saved = reaper.GetExtState(EXT, "python")
  if saved ~= "" and not force and reaper.GetExtState(EXT, "python_ok") == saved then return saved end
  local list = {}
  if saved ~= "" then list[#list + 1] = saved end
  for _, p in ipairs(python_candidates()) do list[#list + 1] = p end
  for _, p in ipairs(list) do
    if test_python(p) then remember_python(p) return p end
  end
  -- A working Python without the modules: offer to install them.
  for _, p in ipairs(list) do
    if not (not IS_WIN and p:sub(1, 1) == "/" and not exists(p)) then
      local r0 = reaper.ExecProcess(q(p) .. ' -c "print(1)"', 20000)
      if r0 and r0:match("^0\n") then
        local answer = reaper.MB("Python found:\n" .. p .. "\n\nbut numpy, scipy or soundfile is missing.\n\n" ..
          "Install them now? (one to a few minutes; REAPER is frozen during the installation)",
          TITLE, 4)
        if answer ~= 6 then return nil end
        local out = reaper.ExecProcess(q(p) .. " -m pip install --user numpy scipy soundfile", 0) or ""
        if test_python(p) then
          remember_python(p)
          reaper.MB("Modules installed. Éclat is ready.", TITLE, 0)
          return p
        end
        msg("Module installation:\n" .. out)
        reaper.MB("The installation failed (details in the console).\n\nIn a terminal:\n  " ..
          p .. " -m pip install numpy scipy soundfile", TITLE, 0)
        return nil
      end
    end
  end
  local ok, p = reaper.GetUserInputs(TITLE .. ": Python", 1,
    "Python with numpy/scipy/soundfile:,extrawidth=380", saved ~= "" and saved or list[1])
  if not ok then return nil end
  local good, err = test_python(p)
  if good then remember_python(p) return p end
  reaper.MB("This Python cannot be used:\n" .. p .. "\n\n" .. tostring(err) ..
    "\n\nIn a terminal:\n  python3 -m pip install numpy scipy soundfile", TITLE, 0)
  return nil
end

---------------------------------------------------------------------------
-- Settings dialog
---------------------------------------------------------------------------
local function yes(s) return (s or ""):lower():match("^[yo]") ~= nil end

local function ask_settings()
  local function get(key, default)
    local v = reaper.GetExtState(EXT, key); return v ~= "" and v or default
  end
  local ok, csv = reaper.GetUserInputs(TITLE, 8,
    "Semitones (negative),Éclat 0 (natural) to 100 (original),Variation (seed),Separate layers? (y/n),Junction EQ? (y/n),Material (body/harmonic),Slope (wide/last),Change Python? (y/n),extrawidth=120",
    table.concat({ get("semitones", "-24"), get("eclat", "30"), get("seed", "0"),
                   get("layers", "y"), get("junction", "n"), get("material", "body"), get("slope", "wide"), "n" }, ","))
  if not ok then return nil end
  local s1, s2, s3, s4, s5, s7, s8, s6 = csv:match("^([^,]*),([^,]*),([^,]*),([^,]*),([^,]*),([^,]*),([^,]*),([^,]*)$")
  local st, ec, sd = tonumber(s1), tonumber(s2), tonumber(s3)
  if not st or st >= 0 or st < -48 then reaper.MB("Semitones: a negative number (-1 to -48).", TITLE, 0) return nil end
  if not ec or ec < 0 or ec > 100 then reaper.MB("Éclat: a number from 0 to 100.", TITLE, 0) return nil end
  sd = math.floor(sd or 0)
  local mat = (s7 or ""):lower():match("^%s*h") and "harmonic" or "body"
  local slope = (s8 or ""):lower():match("^%s*l") and "last" or "wide"
  local r = { semitones = st, eclat = ec, seed = sd, layers = yes(s4), junction = yes(s5), change_python = yes(s6), material = mat, slope = slope }
  reaper.SetExtState(EXT, "semitones", tostring(st), true)
  reaper.SetExtState(EXT, "eclat", tostring(ec), true)
  reaper.SetExtState(EXT, "seed", tostring(sd), true)
  reaper.SetExtState(EXT, "layers", r.layers and "y" or "n", true)
  reaper.SetExtState(EXT, "junction", r.junction and "y" or "n", true)
  reaper.SetExtState(EXT, "material", mat, true)
  reaper.SetExtState(EXT, "slope", slope, true)
  return r
end

---------------------------------------------------------------------------
-- Item preparation
---------------------------------------------------------------------------
local function short(n) return (n:gsub("[%-]", "m"):gsub("%.", "p")) end

local function output_path(file, r)
  local folder = reaper.GetProjectPath()
  if folder == "" then folder = file:match("^(.*)[/\\]") or "." end
  reaper.RecursiveCreateDirectory(folder, 0)
  local base = (file:match("([^/\\]+)$") or "sound"):gsub("%.[^%.]*$", "")
  local stem = string.format("%s_eclat_%sst_e%d%s", base, short(tostring(r.semitones)),
    math.floor(r.eclat + .5), (r.junction and "_j" or "") .. (r.material == "harmonic" and "_h" or "") .. (r.slope == "last" and "_l" or ""))
  local p, k = folder .. SEP .. stem .. ".wav", 1
  while exists(p) do k = k + 1; p = folder .. SEP .. stem .. "_" .. k .. ".wav" end
  return p
end

local function prepare(item, r, warn)
  local take = reaper.GetActiveTake(item)
  if not take or reaper.TakeIsMIDI(take) then return nil, "item without an audio take" end
  local src = reaper.GetMediaItemTake_Source(take)
  local file = reaper.GetMediaSourceFileName(src)
  if file == "" then
    return nil, "section, reversed or file-less source: glue it first"
  end
  local rate = reaper.GetMediaItemTakeInfo_Value(take, "D_PLAYRATE")
  if math.abs(rate - 1) > 1e-6 then warn.rate = true end
  local start = reaper.GetMediaItemTakeInfo_Value(take, "D_STARTOFFS")
  local dur = reaper.GetMediaItemInfo_Value(item, "D_LENGTH") * rate
  local src_len = reaper.GetMediaSourceLength(src)
  if start < 0 then dur = dur + start; start = 0 end
  if start + dur > src_len then dur = src_len - start; warn.loop = true end
  if dur < 0.05 then return nil, "excerpt too short" end
  local out = output_path(file, r)
  return {
    item = item, track = reaper.GetMediaItem_Track(item),
    pos = reaper.GetMediaItemInfo_Value(item, "D_POSITION"),
    file = file, start = start, dur = dur, out = out, status = out .. ".status.txt",
  }
end

---------------------------------------------------------------------------
-- Importing the render
---------------------------------------------------------------------------
local eclat_tracks = {}   -- source track -> { [role] = track created during this run }

local function track_for(job, r, role, label, rank)
  eclat_tracks[job.track] = eclat_tracks[job.track] or {}
  local dest = eclat_tracks[job.track][role]
  if dest and reaper.ValidatePtr2(0, dest, "MediaTrack*") then return dest end
  local idx = math.floor(reaper.GetMediaTrackInfo_Value(job.track, "IP_TRACKNUMBER")) + rank - 1  -- below the source
  reaper.InsertTrackAtIndex(idx, true)
  dest = reaper.GetTrack(0, idx)
  local _, name = reaper.GetSetMediaTrackInfo_String(job.track, "P_NAME", "", false)
  reaper.GetSetMediaTrackInfo_String(dest, "P_NAME", string.format("Éclat %g st · %d%s%s%s", r.semitones,
    math.floor(r.eclat + .5), (r.junction and " · junction" or "") .. (r.material == "harmonic" and " · harmonic" or "") .. (r.slope == "last" and " · last-oct slope" or ""), label ~= "" and (" · " .. label) or "",
    name ~= "" and (" · " .. name) or ""), true)
  eclat_tracks[job.track][role] = dest
  return dest
end

local function place(dest, file, pos)
  local it = reaper.AddMediaItemToTrack(dest)
  local tk = reaper.AddTakeToMediaItem(it)
  local src = reaper.PCM_Source_CreateFromFile(file)
  reaper.SetMediaItemTake_Source(tk, src)
  reaper.SetMediaItemInfo_Value(it, "D_POSITION", pos)
  reaper.SetMediaItemInfo_Value(it, "D_LENGTH", (reaper.GetMediaSourceLength(src)))
  reaper.GetSetMediaItemTakeInfo_String(tk, "P_NAME", file:match("([^/\\]+)$"), true)
  if reaper.PCM_Source_BuildPeaks(src, 0) ~= 0 then
    local t0 = reaper.time_precise()
    while reaper.PCM_Source_BuildPeaks(src, 1) ~= 0 and reaper.time_precise() - t0 < 10 do end
    reaper.PCM_Source_BuildPeaks(src, 2)
  end
end

local function layers_of(out)
  local base = out:gsub("%.wav$", "")
  return base .. "_pitched.wav", base .. "_highs.wav"
end

local function import(job, r)
  reaper.Undo_BeginBlock()
  reaper.PreventUIRefresh(1)
  if r.layers then
    local fp, fh = layers_of(job.out)
    place(track_for(job, r, "pitched", "pitched", 1), fp, job.pos)
    place(track_for(job, r, "highs", "highs (fader = amount)", 2), fh, job.pos)
  else
    place(track_for(job, r, "render", "", 1), job.out, job.pos)
  end
  reaper.PreventUIRefresh(-1)
  reaper.UpdateArrange()
  reaper.Undo_EndBlock("Éclat: import the render", -1)
end

---------------------------------------------------------------------------
-- Progress window (gfx, no extension needed)
---------------------------------------------------------------------------
local W, H = 460, 110
local function draw(l1, l2, l3)
  gfx.set(0.13, 0.13, 0.14); gfx.rect(0, 0, gfx.w, gfx.h, 1)
  gfx.setfont(1, "Arial", 16); gfx.set(0.92, 0.92, 0.92)
  gfx.x, gfx.y = 14, 12; gfx.drawstr(l1 or "")
  gfx.setfont(1, "Arial", 14); gfx.set(0.7, 0.7, 0.72)
  gfx.x, gfx.y = 14, 40; gfx.drawstr(l2 or "")
  gfx.x, gfx.y = 14, 64; gfx.drawstr(l3 or "")
  gfx.set(0.5, 0.5, 0.52); gfx.x, gfx.y = 14, H - 22
  gfx.drawstr("Esc: stop waiting (the current job finishes on its own)")
  gfx.update()
end

---------------------------------------------------------------------------
-- Main loop: one item at a time, in the background
---------------------------------------------------------------------------
local function launch(job, r, py, script_py)
  os.remove(job.status)
  local cmd = table.concat({ q(py), q(script_py), q(job.file), q(job.out),
    "--semitones", tostring(r.semitones), "--eclat", tostring(r.eclat), "--seed", tostring(r.seed),
    "--start", string.format("%.6f", job.start), "--duration", string.format("%.6f", job.dur),
    "--status", q(job.status), r.layers and "--layers" or "", r.junction and "--junction" or "",
    "--material", r.material, "--slope", r.slope }, " ")
  reaper.ExecProcess(cmd, IS_WIN and -2 or -1)   -- do not wait; -2 = minimized window on Windows
  job.t0 = reaper.time_precise()
end

local function main()
  local n = reaper.CountSelectedMediaItems(0)
  if n == 0 then reaper.MB("Select at least one audio item.", TITLE, 0) return end
  local r = ask_settings(); if not r then return end
  local script_py = find_eclat_py(); if not script_py then return end
  local py = find_python(r.change_python); if not py then return end

  local items, jobs, skipped, warn = {}, {}, {}, {}
  for i = 0, n - 1 do items[#items + 1] = reaper.GetSelectedMediaItem(0, i) end
  for i, it in ipairs(items) do
    local job, err = prepare(it, r, warn)
    if job then jobs[#jobs + 1] = job else skipped[#skipped + 1] = "item " .. i .. ": " .. err end
  end
  if #skipped > 0 then msg("Skipped:\n  " .. table.concat(skipped, "\n  ")) end
  if warn.rate then msg("Note: the take playback rate is ignored (Éclat applies its own pitch-down).") end
  if warn.loop then msg("Note: looped items: only the first pass of the file is processed.") end
  if #jobs == 0 then reaper.MB("No usable item (see the console).", TITLE, 0) return end

  gfx.init(TITLE, W, H)
  local k, done, errors = 1, 0, {}
  launch(jobs[1], r, py, script_py)

  local function loop()
    local key = gfx.getchar()
    if key == 27 or key == -1 then
      msg("Stopped waiting. Renders not imported yet, if any: see the project folder.")
      gfx.quit(); return
    end
    local job = jobs[k]
    local s = read(job.status)
    local elapsed = reaper.time_precise() - job.t0
    local finished = false
    if not s then
      if elapsed > 20 then
        errors[#errors + 1] = "Python did not start (check its path: run again with \"Change Python?\" = y)"
        finished = true
      end
    elseif s:match("^ok") then
      local fp, fh = layers_of(job.out)
      if exists(job.out) and (not r.layers or (exists(fp) and exists(fh))) then import(job, r); done = done + 1
      else errors[#errors + 1] = "render not found: " .. job.out end
      msg((s:match("^ok\n(.*)") or "") .. "\n  -> " .. job.out)
      finished = true
    elseif s:match("^error") then
      errors[#errors + 1] = (s:match("^error\n(.*)") or s)
      finished = true
    end
    if finished then
      os.remove(job.status)
      k = k + 1
      if k > #jobs then
        gfx.quit()
        if #errors > 0 then
          msg("Errors:\n" .. table.concat(errors, "\n---\n"))
          reaper.MB(string.format("%d render(s) imported, %d error(s): see the console.", done, #errors), TITLE, 0)
        end
        return
      end
      launch(jobs[k], r, py, script_py)
      job = jobs[k]
    end
    local step = s and s:match("^running\n(.*)") or "starting Python"
    draw(string.format("Item %d / %d  ·  %g semitones  ·  Éclat %g", k, #jobs, r.semitones, r.eclat),
      string.format("%s  ·  %d s", step, math.floor(reaper.time_precise() - job.t0)),
      (job.file:match("([^/\\]+)$") or ""))
    reaper.defer(loop)
  end
  loop()
end

main()
