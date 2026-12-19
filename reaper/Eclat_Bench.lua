-- @description Éclat bench: blind listening test of Éclat versions against a true reference
-- @author Jannots1
-- @version 0.1
-- @noindex
-- @about
--   Needs an item whose file is 88.2 kHz or more and really contains ultrasound
--   (e.g. a 96 or 192 kHz recording made with a wide-band microphone).
--
--   1st run on an item: asks for the semitones, the Éclat setting and blind mode, then runs
--      bench.py in the background. It builds:
--        REF  = the full-resolution file pitched down (real ultrasound brought down = the truth),
--        and the versions to compare, made from the same excerpt converted to 48 kHz
--        (what Éclat normally gets): pitched only, Éclat v3, v3 + junction EQ, ...
--      All are loudness matched, 48 kHz float. They arrive on a new track under the source,
--      in ONE item with one take per version. Press T (next take) to switch while playing.
--      In blind mode the takes are named A, B, C... in random order.
--   2nd run on that bench item: one rating per take (0 to 10) and a comment. The takes are then
--      renamed with their real version, and a row per version is added to
--      Eclat_bench_results.csv in the project folder (send this file back as feedback).
--
--   The reference is only reliable up to (top of what the microphone recorded) / (pitch factor):
--   the console shows that limit. Measurements (energy, junction dip, motion, sparseness) are
--   computed in that reliable zone only.
--   Requires bench.py and eclat.py (next to this script, or in ../eclat/) and a Python set up
--   by the main Éclat script (run "Éclat: pitch a sound down..." once first).

local TITLE = "Éclat bench"
local EXT = "Jannots1_Eclat"
local KEY = "P_EXT:eclat_bench"
local IS_WIN = reaper.GetOS():find("Win") ~= nil
local SEP = IS_WIN and "\\" or "/"
local FOLDER = debug.getinfo(1, "S").source:match("@?(.*[/\\])") or ""

local function msg(t) reaper.ShowConsoleMsg("[Éclat bench] " .. t .. "\n") end
local function exists(p) local f = io.open(p, "rb"); if f then f:close() return true end return false end
local function read(p) local f = io.open(p, "rb"); if not f then return nil end local s = f:read("a"); f:close(); return s end
local function q(s) return '"' .. s .. '"' end
local function yes(s) return (s or ""):lower():match("^[yo]") ~= nil end
local function basename(p) return p:match("([^/\\]+)$") or p end
local function dirname(p) return p:match("^(.*)[/\\]") or "." end

local function split(s, sep)
  local t = {}
  for field in (s .. sep):gmatch("(.-)" .. sep) do t[#t + 1] = field end
  return t
end

local function find_bench_py()
  local saved = reaper.GetExtState(EXT, "eclat_py")
  local list = { FOLDER .. "bench.py", FOLDER .. ".." .. SEP .. "eclat" .. SEP .. "bench.py" }
  if saved ~= "" then list[#list + 1] = dirname(saved) .. SEP .. "bench.py" end
  for _, p in ipairs(list) do
    if exists(p) and exists(dirname(p) .. SEP .. "eclat.py") then return p end
  end
  reaper.MB("bench.py (with eclat.py next to it) was not found next to this script or in ../eclat/.", TITLE, 0)
end

local function get_python()
  local py = reaper.GetExtState(EXT, "python")
  if py ~= "" and reaper.GetExtState(EXT, "python_ok") == py then return py end
  reaper.MB("Python is not set up yet.\n\nRun the main script \"Éclat: pitch a sound down...\" once first: " ..
    "it finds Python and installs what is needed.", TITLE, 0)
end

-- summary.csv written by bench.py: label;version;file;loudness_lu;energy_db;junction_dip_db;motion;sparseness
local function read_summary(path)
  local s = read(path); if not s then return nil end
  local rows, head = {}, nil
  for line in s:gmatch("[^\r\n]+") do
    local f = split(line, ";")
    if not head then head = f
    else
      local r = {}
      for i, h in ipairs(head) do r[h] = f[i] or "" end
      rows[#rows + 1] = r
    end
  end
  return rows
end

---------------------------------------------------------------------------
-- Rating an existing bench item
---------------------------------------------------------------------------
local function rate(item, info)
  local f = split(info, "|")   -- summary path | source file | start | duration | semitones | eclat | blind
  local summary, src, start, dur, st, ec, blind = f[1], f[2], f[3], f[4], f[5], f[6], f[7]
  local rows = read_summary(summary or "")
  if not rows then reaper.MB("Bench files not found:\n" .. tostring(summary), TITLE, 0) return end
  local _, rated = reaper.GetSetMediaItemInfo_String(item, "P_EXT:eclat_bench_rated", "", false)
  if rated == "1" and reaper.MB("This bench item was already rated. Rate it again (adds new rows)?", TITLE, 4) ~= 6 then return end

  local cands = {}
  for _, r in ipairs(rows) do if r.label ~= "REF" then cands[#cands + 1] = r end end
  local caps, defs = {}, {}
  for _, r in ipairs(cands) do
    caps[#caps + 1] = ((blind == "1" and r.label or (r.label .. " " .. r.version)) .. ": rating 0-10"):gsub(",", "")
    defs[#defs + 1] = ""
  end
  caps[#caps + 1] = "Comment"; defs[#defs + 1] = ""
  local ok, out = reaper.GetUserInputs(TITLE .. ": rate each take (REF = 10)", #caps,
    table.concat(caps, ",") .. ",separator=|,extrawidth=260", table.concat(defs, "|"))
  if not ok then return end
  local ans = split(out, "|")
  local comment = (ans[#caps] or ""):gsub("[;\r\n]", " ")

  local res = reaper.GetProjectPath()
  if res == "" then res = dirname(summary) end
  res = res .. SEP .. "Eclat_bench_results.csv"
  local new = not exists(res)
  local fh = io.open(res, "a")
  if not fh then reaper.MB("Cannot write:\n" .. res, TITLE, 0) return end
  if new then
    fh:write("date;source;start_s;duration_s;semitones;eclat;blind;label;version;rating;loudness_lu;" ..
      "energy_db;junction_dip_db;motion;sparseness;comment\n")
  end
  local date = os.date("%Y-%m-%d %H:%M")
  local lines = {}
  for i, r in ipairs(cands) do
    local note = tonumber(ans[i] or "")
    fh:write(table.concat({ date, basename(src), start, dur, st, ec, blind == "1" and "yes" or "no",
      r.label, r.version, note and tostring(note) or "", r.loudness_lu, r.energy_db, r.junction_dip_db,
      r.motion, r.sparseness, comment }, ";") .. "\n")
    lines[#lines + 1] = string.format("  %s = %-28s rating %-4s energy %5s dB  junction %5s dB  motion %4s  sparseness %4s",
      r.label, r.version, note and tostring(note) or "-", r.energy_db, r.junction_dip_db, r.motion, r.sparseness)
  end
  fh:close()

  -- reveal: rename the takes with their real version
  reaper.Undo_BeginBlock()
  local by_label = {}
  for _, r in ipairs(rows) do by_label[r.label] = r end
  for t = 0, reaper.CountTakes(item) - 1 do
    local tk = reaper.GetTake(item, t)
    local _, lab = reaper.GetSetMediaItemTakeInfo_String(tk, "P_EXT:eclat_label", "", false)
    local r = by_label[lab]
    if r and lab ~= "REF" then
      local note
      for i, c in ipairs(cands) do if c.label == lab then note = tonumber(ans[i] or "") end end
      reaper.GetSetMediaItemTakeInfo_String(tk, "P_NAME", string.format("%s = %s%s", lab, r.version,
        note and string.format(" (%g/10)", note) or ""), true)
    end
  end
  reaper.GetSetMediaItemInfo_String(item, "P_EXT:eclat_bench_rated", "1", true)
  reaper.UpdateArrange()
  reaper.Undo_EndBlock("Éclat bench: rate and reveal", -1)
  msg(string.format("%s · %s st · Éclat %s\n%s\nMeasured against the reference in its reliable zone " ..
    "(energy 0 dB, junction 0 dB, motion 1, sparseness 1 = like the truth).\nSaved to: %s",
    basename(src), st, ec, table.concat(lines, "\n"), res))
end

---------------------------------------------------------------------------
-- Building a new bench
---------------------------------------------------------------------------
local function import(job, rows)
  reaper.Undo_BeginBlock()
  reaper.PreventUIRefresh(1)
  local idx = math.floor(reaper.GetMediaTrackInfo_Value(job.track, "IP_TRACKNUMBER"))
  reaper.InsertTrackAtIndex(idx, true)
  local tr = reaper.GetTrack(0, idx)
  reaper.GetSetMediaTrackInfo_String(tr, "P_NAME", string.format("Éclat bench · %g st · %g%s",
    job.st, job.ec, job.blind and " · blind" or ""), true)
  local it = reaper.AddMediaItemToTrack(tr)
  reaper.SetMediaItemInfo_Value(it, "D_POSITION", job.pos)
  local len = 0
  local dir = dirname(job.summary)
  for _, r in ipairs(rows) do
    local tk = reaper.AddTakeToMediaItem(it)
    local src = reaper.PCM_Source_CreateFromFile(dir .. SEP .. r.file)
    reaper.SetMediaItemTake_Source(tk, src)
    len = math.max(len, (reaper.GetMediaSourceLength(src)))
    local name = r.label == "REF" and "REF (true reference)" or (job.blind and r.label or (r.label .. " " .. r.version))
    reaper.GetSetMediaItemTakeInfo_String(tk, "P_NAME", name, true)
    reaper.GetSetMediaItemTakeInfo_String(tk, "P_EXT:eclat_label", r.label, true)
    if reaper.PCM_Source_BuildPeaks(src, 0) ~= 0 then
      local t0 = reaper.time_precise()
      while reaper.PCM_Source_BuildPeaks(src, 1) ~= 0 and reaper.time_precise() - t0 < 10 do end
      reaper.PCM_Source_BuildPeaks(src, 2)
    end
  end
  reaper.SetMediaItemInfo_Value(it, "D_LENGTH", len)
  reaper.SetActiveTake(reaper.GetTake(it, 0))
  reaper.GetSetMediaItemInfo_String(it, KEY, table.concat({ job.summary, job.file,
    string.format("%.3f", job.start), string.format("%.3f", job.dur), tostring(job.st), tostring(job.ec),
    job.blind and "1" or "0" }, "|"), true)
  reaper.SelectAllMediaItems(0, false)
  reaper.SetMediaItemSelected(it, true)
  reaper.PreventUIRefresh(-1)
  reaper.UpdateArrange()
  reaper.Undo_EndBlock("Éclat bench: create", -1)
end

local function build(item)
  local take = reaper.GetActiveTake(item)
  if not take or reaper.TakeIsMIDI(take) then reaper.MB("Select an audio item.", TITLE, 0) return end
  local src = reaper.GetMediaItemTake_Source(take)
  local file = reaper.GetMediaSourceFileName(src)
  if file == "" then reaper.MB("Section, reversed or file-less source: glue it first.", TITLE, 0) return end
  local sr = reaper.GetMediaSourceSampleRate(src)
  if sr < 88200 then
    reaper.MB(string.format("This file is %g kHz.\n\nThe bench needs a recording at 88.2 kHz or more that " ..
      "really contains ultrasound: it is pitched down to build the true reference.", sr / 1000), TITLE, 0)
    return
  end
  local bench_py = find_bench_py(); if not bench_py then return end
  local py = get_python(); if not py then return end

  local function get(k, d) local v = reaper.GetExtState(EXT, k); return v ~= "" and v or d end
  local ok, csv = reaper.GetUserInputs(TITLE, 3, "Semitones (negative),Éclat 0 to 100,Blind test? (y/n),extrawidth=80",
    table.concat({ get("semitones", "-24"), get("eclat", "30"), get("bench_blind", "y") }, ","))
  if not ok then return end
  local s1, s2, s3 = csv:match("^([^,]*),([^,]*),([^,]*)$")
  local st, ec = tonumber(s1), tonumber(s2)
  if not st or st >= 0 or st < -48 then reaper.MB("Semitones: a negative number (-1 to -48).", TITLE, 0) return end
  if not ec or ec < 0 or ec > 100 then reaper.MB("Éclat: a number from 0 to 100.", TITLE, 0) return end
  local blind = yes(s3)
  reaper.SetExtState(EXT, "bench_blind", blind and "y" or "n", true)

  local rate_ = reaper.GetMediaItemTakeInfo_Value(take, "D_PLAYRATE")
  local start = reaper.GetMediaItemTakeInfo_Value(take, "D_STARTOFFS")
  local dur = reaper.GetMediaItemInfo_Value(item, "D_LENGTH") * rate_
  local src_len = reaper.GetMediaSourceLength(src)
  if start < 0 then dur = dur + start; start = 0 end
  if start + dur > src_len then dur = src_len - start end
  if dur < 0.1 then reaper.MB("Excerpt too short (under 100 ms).", TITLE, 0) return end
  if dur > 30 then
    if reaper.MB(string.format("The excerpt lasts %.0f s; at %g st the bench files last %.0f s each.\n\n" ..
      "A 3 to 10 s excerpt is enough. Continue anyway?", dur, st, dur * 2 ^ (-st / 12)), TITLE, 4) ~= 6 then return end
  end

  local root = reaper.GetProjectPath()
  if root == "" then root = dirname(file) end
  local stem = string.format("%s_%sst_e%d", basename(file):gsub("%.[^%.]*$", ""),
    (tostring(st):gsub("%-", "m"):gsub("%.", "p")), math.floor(ec + .5))
  local out, k = root .. SEP .. "Eclat_bench" .. SEP .. stem, 1
  while exists(out .. SEP .. "summary.csv") do k = k + 1; out = root .. SEP .. "Eclat_bench" .. SEP .. stem .. "_" .. k end
  reaper.RecursiveCreateDirectory(out, 0)
  local status = out .. SEP .. "status.txt"
  os.remove(status)
  local job = { track = reaper.GetMediaItem_Track(item), pos = reaper.GetMediaItemInfo_Value(item, "D_POSITION"),
    file = file, start = start, dur = dur, st = st, ec = ec, blind = blind, summary = out .. SEP .. "summary.csv" }
  local cmd = table.concat({ q(py), q(bench_py), q(file), q(out), "--semitones", tostring(st), "--eclat", tostring(ec),
    "--start", string.format("%.6f", start), "--duration", string.format("%.6f", dur),
    "--status", q(status), blind and "--blind" or "" }, " ")
  reaper.ExecProcess(cmd, IS_WIN and -2 or -1)
  local t0 = reaper.time_precise()

  gfx.init(TITLE, 460, 100)
  local function loop()
    local key = gfx.getchar()
    if key == 27 or key == -1 then msg("Stopped waiting. Bench files (if any): " .. out); gfx.quit() return end
    local s = read(status)
    local el = reaper.time_precise() - t0
    if (not s and el > 20) then
      gfx.quit(); reaper.MB("Python did not start. Run the main Éclat script with \"Change Python?\" = y.", TITLE, 0) return
    end
    if s and s:match("^ok") then
      gfx.quit(); os.remove(status)
      local rows = read_summary(job.summary)
      if not rows then reaper.MB("summary.csv not found in:\n" .. out, TITLE, 0) return end
      import(job, rows)
      msg((s:match("^ok\n(.*)") or "") .. "\n  Press T (next take) while playing to switch versions. " ..
        "Run this action again on the bench item to rate the takes.")
      if not blind then
        for _, r in ipairs(rows) do
          if r.label ~= "REF" then
            msg(string.format("  %s %-28s energy %5s dB  junction %5s dB  motion %4s  sparseness %4s",
              r.label, r.version, r.energy_db, r.junction_dip_db, r.motion, r.sparseness))
          end
        end
      end
      return
    end
    if s and s:match("^error") then
      gfx.quit(); msg("Error:\n" .. (s:match("^error\n(.*)") or s))
      reaper.MB("The bench failed: see the console.", TITLE, 0) return
    end
    gfx.set(0.13, 0.13, 0.14); gfx.rect(0, 0, gfx.w, gfx.h, 1)
    gfx.setfont(1, "Arial", 16); gfx.set(0.92, 0.92, 0.92); gfx.x, gfx.y = 14, 12
    gfx.drawstr(string.format("Bench · %g semitones · Éclat %g", st, ec))
    gfx.setfont(1, "Arial", 14); gfx.set(0.7, 0.7, 0.72); gfx.x, gfx.y = 14, 40
    gfx.drawstr(string.format("%s  ·  %d s", s and s:match("^running\n(.*)") or "starting Python", math.floor(el)))
    gfx.set(0.5, 0.5, 0.52); gfx.x, gfx.y = 14, 72; gfx.drawstr("Esc: stop waiting")
    gfx.update()
    reaper.defer(loop)
  end
  loop()
end

local item = reaper.GetSelectedMediaItem(0, 0)
if not item then
  reaper.MB("Select one audio item (88.2 kHz or more) to build a bench, or a bench item to rate it.", TITLE, 0)
else
  local _, info = reaper.GetSetMediaItemInfo_String(item, KEY, "", false)
  if info ~= "" then rate(item, info) else build(item) end
end
