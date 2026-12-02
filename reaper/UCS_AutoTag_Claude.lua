-- @description UCS: Auto-tag regions with Claude (track names -> UCS region tags)
-- @version 1.0
-- @author Jannots1
-- @changelog Initial release.
-- @provides [nomain] UCS_v8.2.1_CatIDs.tsv
-- @about
--   Tags REAPER regions with UCS data, using Claude Code (the `claude` command line, with your
--   Claude subscription; no API key needed).
--
--   1. For each region, the script collects the names of the tracks that have items inside it
--      (your sound description), the region length and the number of items (sausages).
--   2. It runs `claude -p` in the background with these descriptions, the tagging rules and the
--      UCS v8.2.1 CatID list, and gets back a CatID, FX Name, Description and Keywords per region.
--   3. You review and edit the proposals in a table, then apply them: the tags are written into
--      the region names (Category=...;CatID=...;Explanations=...;), together with the project
--      defaults (Location, Microphone, RecMedium, Designer, Library...).
--   4. Render with your presets that use $region(Tag)[;] wildcards.
--
--   Requirements: ReaImGui (ReaPack), Claude Code installed and logged in (`claude` command).

local proj = 0
local SCRIPT_NAME = "UCS Auto-Tag (Claude)"
local EXT = "UCS_AutoTag"

if not reaper.ImGui_GetBuiltinPath then
  reaper.MB("This script requires ReaImGui. Install it with ReaPack (ReaTeam Extensions).", SCRIPT_NAME, 0)
  return
end
package.path = reaper.ImGui_GetBuiltinPath() .. '/?.lua'
local ImGui = require 'imgui' '0.9'

local SCRIPT_DIR = debug.getinfo(1, "S").source:match("^@?(.*[\\/])") or ""
local UCS_FILE = SCRIPT_DIR .. "UCS_v8.2.1_CatIDs.tsv"

------------------------------------------------------------
-- Small helpers
------------------------------------------------------------
local function trim(s) return (s or ""):match("^%s*(.-)%s*$") end

local function file_exists(p)
  local f = io.open(p, "rb"); if f then f:close(); return true end; return false
end

local function read_file(p)
  local f = io.open(p, "rb"); if not f then return nil end
  local s = f:read("*a"); f:close(); return s
end

local function write_file(p, s)
  local f = io.open(p, "wb"); if not f then return false end
  f:write(s); f:close(); return true
end

local function clean_value(v)
  v = trim(v):gsub(";", ","):gsub("=", "-")
  return v
end

local function clean_name_part(v)
  return (clean_value(v):gsub('[\\/:%*%?"<>|]', ""))
end

------------------------------------------------------------
-- Minimal JSON (encode strings / decode Claude's answer)
------------------------------------------------------------
local function json_str(s)
  s = tostring(s or "")
  s = s:gsub('[%c"\\]', function(c)
    local map = { ['"'] = '\\"', ['\\'] = '\\\\', ['\n'] = '\\n', ['\r'] = '\\r', ['\t'] = '\\t' }
    return map[c] or string.format("\\u%04x", c:byte())
  end)
  return '"' .. s .. '"'
end

local function json_decode(str)
  local pos = 1
  local function ws() pos = str:find("[^%s]", pos) or (#str + 1) end
  local parse
  local function utf8_char(cp)
    if cp < 0x80 then return string.char(cp)
    elseif cp < 0x800 then return string.char(0xC0 | (cp >> 6), 0x80 | (cp & 0x3F))
    else return string.char(0xE0 | (cp >> 12), 0x80 | ((cp >> 6) & 0x3F), 0x80 | (cp & 0x3F)) end
  end
  local function parse_string()
    pos = pos + 1
    local out = {}
    while true do
      local c = str:sub(pos, pos)
      if c == "" then error("unterminated string") end
      if c == '"' then pos = pos + 1; break end
      if c == "\\" then
        local n = str:sub(pos + 1, pos + 1)
        local map = { b = "\b", f = "\f", n = "\n", r = "\r", t = "\t", ['"'] = '"', ["\\"] = "\\", ["/"] = "/" }
        if n == "u" then
          out[#out + 1] = utf8_char(tonumber(str:sub(pos + 2, pos + 5), 16) or 63); pos = pos + 6
        else
          out[#out + 1] = map[n] or n; pos = pos + 2
        end
      else
        out[#out + 1] = c; pos = pos + 1
      end
    end
    return table.concat(out)
  end
  function parse()
    ws()
    local c = str:sub(pos, pos)
    if c == "{" then
      local obj = {}; pos = pos + 1; ws()
      if str:sub(pos, pos) == "}" then pos = pos + 1; return obj end
      while true do
        ws(); local k = parse_string(); ws()
        if str:sub(pos, pos) ~= ":" then error("expected ':' at " .. pos) end
        pos = pos + 1; obj[k] = parse(); ws()
        local d = str:sub(pos, pos); pos = pos + 1
        if d == "}" then return obj elseif d ~= "," then error("expected ',' or '}' at " .. pos) end
      end
    elseif c == "[" then
      local arr = {}; pos = pos + 1; ws()
      if str:sub(pos, pos) == "]" then pos = pos + 1; return arr end
      while true do
        arr[#arr + 1] = parse(); ws()
        local d = str:sub(pos, pos); pos = pos + 1
        if d == "]" then return arr elseif d ~= "," then error("expected ',' or ']' at " .. pos) end
      end
    elseif c == '"' then return parse_string()
    elseif str:sub(pos, pos + 3) == "true" then pos = pos + 4; return true
    elseif str:sub(pos, pos + 4) == "false" then pos = pos + 5; return false
    elseif str:sub(pos, pos + 3) == "null" then pos = pos + 4; return nil
    else
      local num = str:match("^-?%d+%.?%d*[eE]?[-+]?%d*", pos)
      if not num or num == "" then error("unexpected character at " .. pos) end
      pos = pos + #num; return tonumber(num)
    end
  end
  return parse()
end

------------------------------------------------------------
-- UCS list
------------------------------------------------------------
local UCS_TEXT = read_file(UCS_FILE)
local UCS = {}
if UCS_TEXT then
  for line in UCS_TEXT:gmatch("[^\n]+") do
    local id, cat, sub = line:match("^([^\t]+)\t([^\t]+)\t([^\t]+)")
    if id and id ~= "CatID" then UCS[id] = { cat = cat, sub = sub } end
  end
end

------------------------------------------------------------
-- Project defaults (stored in the project)
------------------------------------------------------------
local DEFAULT_KEYS = { "Location", "Microphone", "Perspective", "RecMedium", "Library", "Designer", "VendorCategory", "SourceID" }
local defaults = {}
for _, k in ipairs(DEFAULT_KEYS) do
  local _, v = reaper.GetProjExtState(proj, EXT, k); defaults[k] = v or ""
end
local function save_defaults()
  for _, k in ipairs(DEFAULT_KEYS) do reaper.SetProjExtState(proj, EXT, k, defaults[k]) end
end

local settings = {
  claude_cmd = reaper.GetExtState(EXT, "claude_cmd"),
  model = reaper.GetExtState(EXT, "model"),
}
if settings.claude_cmd == "" then
  local appdata = os.getenv("APPDATA") or ""
  local guess = appdata .. "\\npm\\claude.cmd"
  settings.claude_cmd = file_exists(guess) and guess or "claude"
end

------------------------------------------------------------
-- Regions and their descriptions
------------------------------------------------------------
local function parse_tags(name)
  local t = {}
  for k, v in (name or ""):gmatch("([%w_]+)=([^;]*);") do t[k] = v end
  return t
end

local function collect_regions(only_selected_time, include_tagged)
  local regs = {}
  local ts_start, ts_end = reaper.GetSet_LoopTimeRange2(proj, false, false, 0, 0, false)
  local _, nm, nr = reaper.CountProjectMarkers(proj)
  for i = 0, nm + nr - 1 do
    local _, isrgn, pos, rend, name, idx = reaper.EnumProjectMarkers3(proj, i)
    if isrgn then
      local in_sel = (ts_end <= ts_start) or (pos < ts_end and rend > ts_start)
      local tagged = (name or ""):find("CatID=", 1, true) ~= nil
      if (not only_selected_time or in_sel) and (include_tagged or not tagged) then
        regs[#regs + 1] = { pos = pos, rend = rend, name = name, idx = idx, tagged = tagged }
      end
    end
  end
  table.sort(regs, function(a, b) return a.pos < b.pos end)

  -- Track names with unmuted items overlapping each region
  for _, r in ipairs(regs) do
    local per_track = {}
    for ti = 0, reaper.CountTracks(proj) - 1 do
      local tr = reaper.GetTrack(proj, ti)
      local _, tname = reaper.GetTrackName(tr)
      local overlap, count, take_name, spans = 0, 0, nil, {}
      for ii = 0, reaper.CountTrackMediaItems(tr) - 1 do
        local it = reaper.GetTrackMediaItem(tr, ii)
        if reaper.GetMediaItemInfo_Value(it, "B_MUTE") == 0 then
          local p = reaper.GetMediaItemInfo_Value(it, "D_POSITION")
          local e = p + reaper.GetMediaItemInfo_Value(it, "D_LENGTH")
          local o = math.min(e, r.rend) - math.max(p, r.pos)
          if o > 0.01 then
            overlap = overlap + o; count = count + 1
            spans[#spans + 1] = { math.max(p, r.pos), math.min(e, r.rend) }
            if not take_name then
              local tk = reaper.GetActiveTake(it)
              if tk then take_name = reaper.GetTakeName(tk) end
            end
          end
        end
      end
      if overlap > 0 then
        -- Gaps between consecutive items (silence) = separate variations, not an edited continuous take
        table.sort(spans, function(a, b) return a[1] < b[1] end)
        local gaps, last_end = 0, nil
        for _, s in ipairs(spans) do
          if last_end and s[1] > last_end + 0.05 then gaps = gaps + 1 end
          last_end = math.max(last_end or s[2], s[2])
        end
        per_track[#per_track + 1] = { name = tname, overlap = overlap, count = count, take = take_name,
                                      avg = overlap / count, gaps = gaps }
      end
    end
    table.sort(per_track, function(a, b) return a.overlap > b.overlap end)
    local names = {}
    for _, t in ipairs(per_track) do names[#names + 1] = t.name end
    r.track_names = names
    r.item_count = per_track[1] and per_track[1].count or 0
    r.take_name = per_track[1] and per_track[1].take or ""
    local main = per_track[1]
    -- Sausage: several short items separated by silence
    r.variations = (main and main.count > 1 and main.gaps >= main.count - 1 and main.avg < 20) and main.count or 0
  end
  return regs
end

------------------------------------------------------------
-- Prompt
------------------------------------------------------------
local RULES = [[
You are an experienced sound librarian, expert in the Universal Category System (UCS v8.2.1).
Tag each REAPER region below. The sound description comes from the track names (written by the
recordist), plus the region length and the number of items in it. You have NOT listened to the sounds.

Rules:
- "catid": exactly one CatID from the UCS list below. Never invent a CatID. Classify by what is heard
  (material / action / environment), not by possible future use.
- "fxname": short, clear English FX Name in Title Case (about 2 to 6 words), no obscure abbreviations,
  never use these characters: ; = / \ : * ? " < > |
- "description": one or two factual, searchable English sentences. Do not claim you listened.
- "keywords": 8 to 15 relevant English keywords, comma-separated, no duplicates, no filler.
- If "variations" is greater than 0, the region is a series of separate variations (sausage): end the
  description with "Series of N variations." (N = variations) and add the keyword "Variations".
  If "variations" is 0, do not mention variations: several items then just form one edited continuous sound.
- Keep vocabulary, casing and structure consistent across regions.
- "notes": short English remarks only when useful: uncertainty, 1 or 2 plausible alternative CatIDs
  and why, deductions you made, near-duplicate regions. Empty string otherwise.
- Never use ";" or "=" in any value.

Output ONLY a JSON array, no prose and no code fences. One object per region, same order:
[{"id": <region id>, "catid": "...", "fxname": "...", "description": "...", "keywords": "...", "notes": "..."}]
]]

local function build_prompt(regs)
  local items = {}
  for i, r in ipairs(regs) do
    local tn = {}
    for _, n in ipairs(r.track_names) do tn[#tn + 1] = json_str(n) end
    items[#items + 1] = string.format('{"id": %d, "track_names": [%s], "take_name": %s, "length_seconds": %.1f, "item_count": %d, "variations": %d}',
      i, table.concat(tn, ", "), json_str(r.take_name), r.rend - r.pos, r.item_count, r.variations)
  end
  return RULES .. "\nRegions:\n[\n" .. table.concat(items, ",\n") .. "\n]\n\nUCS v8.2.1 list (tab-separated):\n" .. UCS_TEXT
end

------------------------------------------------------------
-- Running Claude Code in the background
------------------------------------------------------------
local TMP = (os.getenv("TEMP") or reaper.GetResourcePath()) .. "\\UCS_AutoTag"
reaper.RecursiveCreateDirectory(TMP, 0)
local F_PROMPT, F_OUT, F_ERR, F_DONE, F_BAT =
  TMP .. "\\prompt.txt", TMP .. "\\out.txt", TMP .. "\\err.txt", TMP .. "\\done.txt", TMP .. "\\run.bat"

local job = nil -- { start = time }

local function start_claude(prompt)
  os.remove(F_OUT); os.remove(F_ERR); os.remove(F_DONE)
  write_file(F_PROMPT, prompt)
  local model = trim(settings.model)
  local bat = table.concat({
    "@echo off",
    'cd /d "' .. TMP .. '"',
    'call "' .. settings.claude_cmd .. '" -p --output-format text' ..
      (model ~= "" and (' --model ' .. model) or "") ..
      ' < "' .. F_PROMPT .. '" > "' .. F_OUT .. '" 2> "' .. F_ERR .. '"',
    'echo %ERRORLEVEL% > "' .. F_DONE .. '"',
  }, "\r\n") .. "\r\n"
  write_file(F_BAT, bat)
  reaper.ExecProcess('cmd.exe /C "' .. F_BAT .. '"', -2)
  job = { start = reaper.time_precise() }
end

------------------------------------------------------------
-- Tags
------------------------------------------------------------
local TAG_ORDER = {
  "Category", "SubCategory", "CatID", "UserCategory", "VendorCategory", "Explanations",
  "SourceID", "UserData", "Description", "Keywords", "Notes", "Location", "Microphone",
  "Perspective", "RecMedium", "Library", "Designer",
}
local NAME_PARTS = { Category = 1, SubCategory = 1, CatID = 1, UserCategory = 1,
                     VendorCategory = 1, Explanations = 1, SourceID = 1, UserData = 1 }

local function build_tags(row)
  local u = UCS[row.catid] or {}
  local t = {
    Category = u.cat, SubCategory = u.sub, CatID = row.catid, Explanations = row.fxname,
    Description = row.description, Keywords = row.keywords,
    VendorCategory = defaults.VendorCategory ~= "" and (defaults.VendorCategory .. "-") or nil,
    SourceID = defaults.SourceID ~= "" and ("_" .. defaults.SourceID) or nil,
    Location = defaults.Location, Microphone = defaults.Microphone, Perspective = defaults.Perspective,
    RecMedium = defaults.RecMedium, Library = defaults.Library, Designer = defaults.Designer,
  }
  local out = {}
  for _, k in ipairs(TAG_ORDER) do
    local v = t[k]
    if v and v ~= "" then
      v = NAME_PARTS[k] and clean_name_part(v) or clean_value(v)
      out[#out + 1] = k .. "=" .. v .. ";"
    end
  end
  return table.concat(out)
end

------------------------------------------------------------
-- UI state
------------------------------------------------------------
local ctx = ImGui.CreateContext(SCRIPT_NAME)
local state = "setup"      -- setup | waiting | review | done
local opt_selected_time = false
local opt_include_tagged = false
local regions, rows = {}, {}
local message = ""

local function analyze()
  if not UCS_TEXT then message = "UCS list not found: " .. UCS_FILE; return end
  save_defaults()
  reaper.SetExtState(EXT, "claude_cmd", settings.claude_cmd, true)
  reaper.SetExtState(EXT, "model", settings.model, true)
  regions = collect_regions(opt_selected_time, opt_include_tagged)
  if #regions == 0 then message = "No regions to tag (check the options)."; return end
  for _, r in ipairs(regions) do
    if #r.track_names == 0 then r.track_names = { r.name ~= "" and r.name or "(no description)" } end
  end
  message = ""
  start_claude(build_prompt(regions))
  state = "waiting"
end

local function poll_claude()
  if not file_exists(F_DONE) then return end
  job = nil
  local out = read_file(F_OUT) or ""
  local err = read_file(F_ERR) or ""
  local a, b = out:find("%["), nil
  for i = #out, 1, -1 do if out:sub(i, i) == "]" then b = i; break end end
  local ok, data = false, nil
  if a and b then ok, data = pcall(json_decode, out:sub(a, b)) end
  if not ok or type(data) ~= "table" then
    message = "Could not read Claude's answer.\n" .. (err ~= "" and ("Error: " .. err .. "\n") or "") ..
      "Output: " .. out:sub(1, 600)
    state = "setup"; return
  end
  rows = {}
  for i, r in ipairs(regions) do
    local d = {}
    for _, x in ipairs(data) do if tonumber(x.id) == i then d = x; break end end
    rows[i] = {
      apply = true,
      catid = trim(d.catid), fxname = trim(d.fxname), description = trim(d.description),
      keywords = trim(d.keywords), notes = trim(d.notes),
    }
  end
  state = "review"
end

local function apply_rows()
  reaper.Undo_BeginBlock2(proj)
  local n = 0
  for i, row in ipairs(rows) do
    if row.apply and UCS[row.catid] then
      local r = regions[i]
      reaper.SetProjectMarker4(proj, r.idx, true, r.pos, r.rend, build_tags(row), 0, 0)
      n = n + 1
    end
  end
  reaper.Undo_EndBlock2(proj, "UCS Auto-Tag: write region tags", -1)
  reaper.MarkProjectDirty(proj)
  message = n .. " region(s) tagged. Render them with your $region() presets."
  state = "done"
end

------------------------------------------------------------
-- UI drawing
------------------------------------------------------------
local function input(label, value, width)
  if width then ImGui.SetNextItemWidth(ctx, width) end
  local _, v = ImGui.InputText(ctx, label, value or "")
  return v
end

local function draw_setup()
  ImGui.SeparatorText(ctx, "Project defaults (applied to every region)")
  for _, k in ipairs(DEFAULT_KEYS) do defaults[k] = input(k, defaults[k], 360) end

  ImGui.SeparatorText(ctx, "Options")
  _, opt_selected_time = ImGui.Checkbox(ctx, "Only regions inside the time selection", opt_selected_time)
  _, opt_include_tagged = ImGui.Checkbox(ctx, "Include regions that are already tagged", opt_include_tagged)
  if ImGui.TreeNode(ctx, "Claude Code settings") then
    settings.claude_cmd = input("claude command", settings.claude_cmd, 480)
    settings.model = input("model (empty = default, e.g. sonnet, opus)", settings.model, 160)
    ImGui.TreePop(ctx)
  end

  ImGui.Spacing(ctx)
  if ImGui.Button(ctx, "Analyze regions with Claude", 260, 32) then analyze() end
end

local function draw_waiting()
  local t = reaper.time_precise() - (job and job.start or reaper.time_precise())
  ImGui.Text(ctx, string.format("Claude is tagging %d region(s)... %.0f s", #regions, t))
  ImGui.TextDisabled(ctx, "This usually takes 20 to 90 seconds. REAPER stays usable.")
  if ImGui.Button(ctx, "Cancel (ignore the answer)") then job = nil; state = "setup" end
end

local function draw_review()
  ImGui.Text(ctx, "Review and edit, then apply. Unknown CatIDs are shown in red and skipped.")
  local flags = ImGui.TableFlags_Borders | ImGui.TableFlags_RowBg | ImGui.TableFlags_Resizable | ImGui.TableFlags_ScrollY
  local _, avail_h = ImGui.GetContentRegionAvail(ctx)
  if ImGui.BeginTable(ctx, "rows", 7, flags, 0, avail_h - 50) then
    ImGui.TableSetupScrollFreeze(ctx, 0, 1)
    ImGui.TableSetupColumn(ctx, "Apply", ImGui.TableColumnFlags_WidthFixed, 45)
    ImGui.TableSetupColumn(ctx, "Track description", ImGui.TableColumnFlags_WidthStretch, 1.2)
    ImGui.TableSetupColumn(ctx, "CatID", ImGui.TableColumnFlags_WidthFixed, 110)
    ImGui.TableSetupColumn(ctx, "FX Name", ImGui.TableColumnFlags_WidthStretch, 1.3)
    ImGui.TableSetupColumn(ctx, "Description", ImGui.TableColumnFlags_WidthStretch, 2)
    ImGui.TableSetupColumn(ctx, "Keywords", ImGui.TableColumnFlags_WidthStretch, 2)
    ImGui.TableSetupColumn(ctx, "Notes", ImGui.TableColumnFlags_WidthStretch, 1.3)
    ImGui.TableHeadersRow(ctx)
    for i, row in ipairs(rows) do
      local r = regions[i]
      ImGui.PushID(ctx, i)
      ImGui.TableNextRow(ctx)
      ImGui.TableNextColumn(ctx); _, row.apply = ImGui.Checkbox(ctx, "##apply", row.apply)
      ImGui.TableNextColumn(ctx)
      ImGui.TextWrapped(ctx, table.concat(r.track_names, " | "))
      ImGui.TextDisabled(ctx, string.format("%.1f s, %d item(s)", r.rend - r.pos, r.item_count))
      ImGui.TableNextColumn(ctx)
      local known = UCS[row.catid] ~= nil
      if not known then ImGui.PushStyleColor(ctx, ImGui.Col_Text, 0xFF6060FF) end
      ImGui.SetNextItemWidth(ctx, -1); _, row.catid = ImGui.InputText(ctx, "##catid", row.catid)
      if not known then ImGui.PopStyleColor(ctx) end
      if known then ImGui.TextDisabled(ctx, UCS[row.catid].cat .. "-" .. UCS[row.catid].sub) end
      ImGui.TableNextColumn(ctx); ImGui.SetNextItemWidth(ctx, -1); _, row.fxname = ImGui.InputText(ctx, "##fx", row.fxname)
      ImGui.TableNextColumn(ctx); _, row.description = ImGui.InputTextMultiline(ctx, "##desc", row.description, -1, 54)
      ImGui.TableNextColumn(ctx); _, row.keywords = ImGui.InputTextMultiline(ctx, "##kw", row.keywords, -1, 54)
      ImGui.TableNextColumn(ctx); ImGui.TextWrapped(ctx, row.notes)
      ImGui.PopID(ctx)
    end
    ImGui.EndTable(ctx)
  end
  if ImGui.Button(ctx, "Apply tags to regions", 220, 30) then apply_rows() end
  ImGui.SameLine(ctx)
  if ImGui.Button(ctx, "Back", 80, 30) then state = "setup" end
end

local function loop()
  if state == "waiting" and job then poll_claude() end
  ImGui.SetNextWindowSize(ctx, 1200, 620, ImGui.Cond_FirstUseEver)
  local visible, open = ImGui.Begin(ctx, SCRIPT_NAME, true)
  if visible then
    if state == "setup" then draw_setup()
    elseif state == "waiting" then draw_waiting()
    elseif state == "review" then draw_review()
    elseif state == "done" then
      if ImGui.Button(ctx, "Tag more regions") then state = "setup"; message = "" end
    end
    if message ~= "" then ImGui.Spacing(ctx); ImGui.TextWrapped(ctx, message) end
    ImGui.End(ctx)
  end
  if open then reaper.defer(loop) end
end

reaper.defer(loop)
