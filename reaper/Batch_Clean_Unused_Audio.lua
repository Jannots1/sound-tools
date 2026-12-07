-- @description Batch: clean unused audio files from all REAPER projects in a folder
-- @author Jannots1
-- @version 1.0
-- @changelog Initial release.
-- @about
--   Batch equivalent of "File > Clean current project directory..." followed by
--   selecting every unused audio file and "Remove selected files".
--
--   REAPER's clean dialog is modal and cannot be driven by a script, so this script
--   does the same job itself, without opening the projects:
--     1. Finds every .rpp under a root folder (subfolders included, .rpp-bak ignored).
--     2. Reads each .rpp and collects every audio file it references.
--     3. Lists the audio files in each project directory (the .rpp folder, its
--        RECORD_PATH folders and the usual "Audio" / "Media" subfolders).
--     4. A file is UNUSED when no .rpp references it, neither by full path nor by
--        file name in the same project directory (several .rpp in one folder share
--        their media). Media used by projects open in REAPER is always kept, even unsaved.
--     5. Shows the list and the total size in the console, asks for confirmation,
--        then removes the files (Recycle Bin by default) with their .reapeaks.
--
--   Options: Recycle Bin (Windows), move to an "_Unused_Audio" folder, or permanent delete.
--   Optional: js_ReaScriptAPI for the folder browser (otherwise type the path).

local r = reaper
local SCRIPT = "Batch clean unused audio"
local IS_WIN = r.GetOS():find("Win") ~= nil
local SEP = IS_WIN and "\\" or "/"

local AUDIO_EXT = {
  wav = true, wave = true, bwf = true, w64 = true, rf64 = true, aif = true, aiff = true,
  aifc = true, flac = true, mp3 = true, ogg = true, opus = true, wv = true, caf = true,
  m4a = true, aac = true, wma = true, rx2 = true, rex = true, ape = true, mp2 = true,
}
local MEDIA_SUBFOLDERS = { "Audio", "Media", "Audio Files", "Recordings" }
local MOVE_FOLDER = "_Unused_Audio"

---------------------------------------------------------------------------
-- Path helpers
---------------------------------------------------------------------------
local function log(s) r.ShowConsoleMsg(s .. "\n") end

local function ext_of(path)
  local e = path:match("%.([^.\\/]+)$")
  return e and e:lower() or ""
end

local function basename(path) return path:match("([^\\/]+)$") or path end
local function dirname(path) return path:match("^(.*)[\\/][^\\/]*$") or "" end

local function is_abs(p)
  return p:match("^%a:[\\/]") ~= nil or p:match("^[\\/]") ~= nil
end

-- Normalized key used to compare paths: one separator, no "." / "..",
-- lower case on Windows (case-insensitive file system).
local function norm(p)
  p = p:gsub("[\\/]+", "/")
  local lead = p:match("^/") and "/" or ""
  local parts = {}
  for part in p:gmatch("[^/]+") do
    if part == ".." then
      if #parts > 0 then parts[#parts] = nil end
    elseif part ~= "." then
      parts[#parts + 1] = part
    end
  end
  local out = lead .. table.concat(parts, "/")
  if IS_WIN then out = out:lower() end
  return out
end

local function join(a, b)
  if a:sub(-1) == "\\" or a:sub(-1) == "/" then return a .. b end
  return a .. SEP .. b
end

local function exists(path)
  local f = io.open(path, "rb")
  if f then f:close() return true end
  return false
end

local function file_size(path)
  local f = io.open(path, "rb")
  if not f then return 0 end
  local sz = f:seek("end") or 0
  f:close()
  return sz
end

local function dir_exists(path)
  -- True when the folder exists and is not empty (an empty folder has nothing to clean).
  if r.EnumerateFiles(path, 0) or r.EnumerateSubdirectories(path, 0) then return true end
  return false
end

local function fmt_size(b)
  if b >= 1024 ^ 3 then return string.format("%.2f GB", b / 1024 ^ 3) end
  if b >= 1024 ^ 2 then return string.format("%.1f MB", b / 1024 ^ 2) end
  return string.format("%.0f KB", b / 1024)
end

---------------------------------------------------------------------------
-- 1. Find all .rpp files
---------------------------------------------------------------------------
local function find_projects(root, recursive, out)
  r.EnumerateFiles(root, -1) -- refresh cache
  local i = 0
  while true do
    local f = r.EnumerateFiles(root, i)
    if not f then break end
    if ext_of(f) == "rpp" then out[#out + 1] = join(root, f) end
    i = i + 1
  end
  if not recursive then return end
  r.EnumerateSubdirectories(root, -1)
  local j = 0
  while true do
    local d = r.EnumerateSubdirectories(root, j)
    if not d then break end
    if d ~= MOVE_FOLDER and d ~= "$RECYCLE.BIN" and d ~= "System Volume Information" then
      find_projects(join(root, d), recursive, out)
    end
    j = j + 1
  end
end

---------------------------------------------------------------------------
-- 2. Read references from an .rpp
---------------------------------------------------------------------------
local function read_file(path)
  local f = io.open(path, "rb")
  if not f then return nil end
  local s = f:read("a")
  f:close()
  return s
end

-- refs_abs: set of normalized absolute paths referenced by any project
-- names_by_dir[normdir]: set of lower-case file names referenced by projects of that dir
-- record_dirs[normdir]: list of extra media folders (RECORD_PATH)
local function parse_project(rpp, refs_abs, names_by_dir, record_dirs)
  local text = read_file(rpp)
  if not text then
    log("  ! Cannot read " .. rpp)
    return false
  end
  local pdir = dirname(rpp)
  local nd = norm(pdir)
  names_by_dir[nd] = names_by_dir[nd] or {}
  record_dirs[nd] = record_dirs[nd] or {}
  local names = names_by_dir[nd]

  local function add_ref(tok)
    if tok == "" or not AUDIO_EXT[ext_of(tok)] then return end
    local abs = is_abs(tok) and tok or join(pdir, tok)
    refs_abs[norm(abs)] = true
    names[basename(tok):lower()] = true
  end

  for line in text:gmatch("[^\r\n]+") do
    -- Quoted strings ("..." / '...' / `...`) and bare tokens: anything ending in an audio extension.
    for q in line:gmatch('"([^"]*)"') do add_ref(q) end
    for q in line:gmatch("'([^']*)'") do add_ref(q) end
    for q in line:gmatch("`([^`]*)`") do add_ref(q) end
    for t in line:gmatch("%S+") do add_ref((t:gsub("^[\"'`]", ""):gsub("[\"'`]$", ""))) end

    local rp = line:match("^%s*RECORD_PATH%s+(.*)$")
    if rp then
      for p in rp:gmatch('"([^"]*)"') do
        if p ~= "" then
          record_dirs[nd][#record_dirs[nd] + 1] = is_abs(p) and p or join(pdir, p)
        end
      end
      local bare = rp:match("^([^\"%s]+)")
      if bare then record_dirs[nd][#record_dirs[nd] + 1] = is_abs(bare) and bare or join(pdir, bare) end
    end
  end
  return true
end

-- Media of projects currently open in REAPER (catches unsaved recordings).
local function collect_open_projects(refs_abs)
  local p = 0
  while true do
    local proj = r.EnumProjects(p)
    if not proj then break end
    for i = 0, r.CountMediaItems(proj) - 1 do
      local item = r.GetMediaItem(proj, i)
      for t = 0, r.CountTakes(item) - 1 do
        local take = r.GetTake(item, t)
        if take then
          local src = r.GetMediaItemTake_Source(take)
          while src do
            local fn = r.GetMediaSourceFileName(src)
            if fn and fn ~= "" then refs_abs[norm(fn)] = true end
            src = r.GetMediaSourceParent(src)
          end
        end
      end
    end
    p = p + 1
  end
end

---------------------------------------------------------------------------
-- 3. List audio files in a project directory
---------------------------------------------------------------------------
local function list_audio(dir, out, seen)
  local key = norm(dir)
  if seen[key] then return end
  seen[key] = true
  r.EnumerateFiles(dir, -1)
  local i = 0
  while true do
    local f = r.EnumerateFiles(dir, i)
    if not f then break end
    if AUDIO_EXT[ext_of(f)] then out[#out + 1] = join(dir, f) end
    i = i + 1
  end
end

---------------------------------------------------------------------------
-- Removal
---------------------------------------------------------------------------
local function to_recycle_bin(paths)
  local tmp = join(r.GetResourcePath(), "Scripts")
  local list = join(tmp, "_batch_clean_list.txt")
  local ps1 = join(tmp, "_batch_clean_recycle.ps1")
  local f = io.open(list, "wb")
  if not f then return 0, #paths end
  for _, p in ipairs(paths) do f:write(p, "\n") end
  f:close()
  f = io.open(ps1, "wb")
  if not f then return 0, #paths end
  f:write([[
param([string]$List)
Add-Type -AssemblyName Microsoft.VisualBasic
$ok = 0; $ko = 0
foreach ($p in (Get-Content -LiteralPath $List -Encoding UTF8)) {
  if ($p -eq '') { continue }
  try {
    [Microsoft.VisualBasic.FileIO.FileSystem]::DeleteFile($p, 'OnlyErrorDialogs', 'SendToRecycleBin')
    $ok++
  } catch { $ko++; Write-Output ("FAIL " + $p + " : " + $_.Exception.Message) }
}
Write-Output ("RESULT " + $ok + " " + $ko)
]])
  f:close()
  local cmd = 'powershell.exe -NoProfile -ExecutionPolicy Bypass -File "' .. ps1 .. '" -List "' .. list .. '"'
  local res = r.ExecProcess(cmd, 0) or ""
  os.remove(list)
  os.remove(ps1)
  for l in res:gmatch("[^\r\n]+") do
    if l:match("^FAIL") then log("  " .. l) end
  end
  local ok, ko = res:match("RESULT (%d+) (%d+)")
  if not ok then
    log("PowerShell output:\n" .. res)
    return 0, #paths
  end
  return tonumber(ok), tonumber(ko)
end

local function mkdir(path)
  if IS_WIN then
    r.ExecProcess('cmd.exe /C mkdir "' .. path .. '"', 5000)
  else
    r.ExecProcess('/bin/mkdir -p "' .. path .. '"', 5000)
  end
end

local function move_to_folder(entries)
  local ok, ko = 0, 0
  local made = {}
  for _, e in ipairs(entries) do
    local dest_dir = join(e.projdir, MOVE_FOLDER)
    if not made[dest_dir] then mkdir(dest_dir); made[dest_dir] = true end
    local dest = join(dest_dir, basename(e.path))
    local n = 1
    while exists(dest) do
      dest = join(dest_dir, basename(e.path):gsub("(%.[^.]+)$", "_" .. n .. "%1"))
      n = n + 1
    end
    local res, err = os.rename(e.path, dest)
    if res then ok = ok + 1 else ko = ko + 1; log("  FAIL " .. e.path .. " : " .. tostring(err)) end
  end
  return ok, ko
end

local function delete_files(paths)
  local ok, ko = 0, 0
  for _, p in ipairs(paths) do
    local res, err = os.remove(p)
    if res then ok = ok + 1 else ko = ko + 1; log("  FAIL " .. p .. " : " .. tostring(err)) end
  end
  return ok, ko
end

---------------------------------------------------------------------------
-- Main
---------------------------------------------------------------------------
local function ask_settings()
  local root = r.GetExtState(SCRIPT, "root")
  if r.APIExists("JS_Dialog_BrowseForFolder") then
    local rv, folder = r.JS_Dialog_BrowseForFolder("Root folder containing your REAPER projects", root)
    if rv ~= 1 then return nil end
    root = folder
  end
  local mode_default = r.GetExtState(SCRIPT, "mode")
  if mode_default == "" then mode_default = IS_WIN and "recycle" or "move" end
  local ok, csv = r.GetUserInputs(SCRIPT, 3,
    "Root folder,Action (recycle/move/delete),Include subfolders (y/n),extrawidth=400",
    root .. "," .. mode_default .. ",y")
  if not ok then return nil end
  local f_root, f_mode, f_rec = csv:match("^(.*),([^,]*),([^,]*)$")
  if not f_root then return nil end
  f_root = f_root:gsub("^%s+", ""):gsub("%s+$", ""):gsub('^"(.*)"$', "%1"):gsub("[\\/]+$", "")
  f_mode = f_mode:lower():gsub("%s", "")
  if f_mode ~= "recycle" and f_mode ~= "move" and f_mode ~= "delete" then
    r.MB("Action must be recycle, move or delete.", SCRIPT, 0)
    return nil
  end
  if f_mode == "recycle" and not IS_WIN then
    r.MB("Recycle Bin mode is Windows only. Use move or delete.", SCRIPT, 0)
    return nil
  end
  if f_root == "" or not dir_exists(f_root) then
    r.MB("Folder not found or empty:\n" .. f_root, SCRIPT, 0)
    return nil
  end
  r.SetExtState(SCRIPT, "root", f_root, true)
  r.SetExtState(SCRIPT, "mode", f_mode, true)
  return f_root, f_mode, f_rec:lower():sub(1, 1) ~= "n"
end

local function main()
  local root, mode, recursive = ask_settings()
  if not root then return end

  r.ClearConsole()
  log("== " .. SCRIPT .. " ==")
  log("Root: " .. root .. "   Action: " .. mode)

  local projects = {}
  find_projects(root, recursive, projects)
  if #projects == 0 then
    r.MB("No .rpp project found in:\n" .. root, SCRIPT, 0)
    return
  end
  log(#projects .. " project(s) found.\n")

  -- Collect every reference first, so a file used by ANY project is kept.
  local refs_abs, names_by_dir, record_dirs = {}, {}, {}
  local unreadable = 0
  for _, rpp in ipairs(projects) do
    if not parse_project(rpp, refs_abs, names_by_dir, record_dirs) then unreadable = unreadable + 1 end
  end
  collect_open_projects(refs_abs)

  -- Group projects by directory and find unused audio.
  local dirs, dir_order = {}, {}
  for _, rpp in ipairs(projects) do
    local d = dirname(rpp)
    local nd = norm(d)
    if not dirs[nd] then
      dirs[nd] = { path = d, rpps = {} }
      dir_order[#dir_order + 1] = nd
    end
    table.insert(dirs[nd].rpps, basename(rpp))
  end

  local unused, total = {}, 0
  local seen_files = {}
  for _, nd in ipairs(dir_order) do
    local d = dirs[nd]
    local audio, seen = {}, {}
    list_audio(d.path, audio, seen)
    for _, sub in ipairs(MEDIA_SUBFOLDERS) do
      local sp = join(d.path, sub)
      if dir_exists(sp) then list_audio(sp, audio, seen) end
    end
    for _, rd in ipairs(record_dirs[nd] or {}) do
      if dir_exists(rd) then list_audio(rd, audio, seen) end
    end

    local names = names_by_dir[nd] or {}
    local here = {}
    for _, a in ipairs(audio) do
      local key = norm(a)
      if not seen_files[key] then
        seen_files[key] = true
        if not refs_abs[key] and not names[basename(a):lower()] then
          local sz = file_size(a)
          here[#here + 1] = a
          unused[#unused + 1] = { path = a, projdir = d.path, size = sz }
          total = total + sz
        end
      end
    end

    if #here > 0 then
      log("[" .. d.path .. "]  (" .. table.concat(d.rpps, ", ") .. ")")
      for _, a in ipairs(here) do log("    " .. a) end
      log("")
    end
  end

  if unreadable > 0 then log(unreadable .. " project(s) could not be read (skipped).") end
  if #unused == 0 then
    r.MB("No unused audio file found in " .. #projects .. " project(s).", SCRIPT, 0)
    return
  end

  log(string.format("TOTAL: %d unused audio file(s), %s", #unused, fmt_size(total)))

  local verb = ({ recycle = "send to the Recycle Bin", move = "move to \"" .. MOVE_FOLDER .. "\" folders",
                  delete = "PERMANENTLY DELETE" })[mode]
  local msg = string.format(
    "%d unused audio file(s) found (%s) in %d project folder(s).\n" ..
    "The full list is in the ReaScript console.\n\n" ..
    "Their .reapeaks files are removed too.\n\nDo you want to %s these files?",
    #unused, fmt_size(total), #dir_order, verb)
  if mode == "delete" then msg = msg .. "\n\nThis cannot be undone." end
  if r.MB(msg, SCRIPT, 4) ~= 6 then
    log("Cancelled: nothing was removed.")
    return
  end

  -- Peaks files next to the removed audio.
  local peaks = {}
  for _, e in ipairs(unused) do
    local pk = e.path .. ".reapeaks"
    if exists(pk) then peaks[#peaks + 1] = { path = pk, projdir = e.projdir } end
  end

  local ok, ko
  if mode == "recycle" then
    local paths = {}
    for _, e in ipairs(unused) do paths[#paths + 1] = e.path end
    for _, e in ipairs(peaks) do paths[#paths + 1] = e.path end
    ok, ko = to_recycle_bin(paths)
  elseif mode == "move" then
    ok, ko = move_to_folder(unused)
    local pp = {}
    for _, e in ipairs(peaks) do pp[#pp + 1] = e.path end
    delete_files(pp) -- peaks can be rebuilt, no need to keep them
  else
    local paths = {}
    for _, e in ipairs(unused) do paths[#paths + 1] = e.path end
    for _, e in ipairs(peaks) do paths[#paths + 1] = e.path end
    ok, ko = delete_files(paths)
  end

  log(string.format("\nDone: %d file(s) processed, %d failure(s).", ok, ko))
  r.MB(string.format("Done.\n%d file(s) processed, %d failure(s).\nSee the console for details.", ok, ko), SCRIPT, 0)
end

main()
