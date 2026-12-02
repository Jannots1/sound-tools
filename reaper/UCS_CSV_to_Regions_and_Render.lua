-- @description UCS: CSV -> region name tags (for $region(Tag)[;] render wildcards)
-- @version 2.0
-- @author Jannots1
-- @changelog
--   Breaking change: the script no longer renders. It writes UCS tags into region names
--   (Category=...;SubCategory=...;CatID=...;Explanations=...;), so a normal REAPER render with
--   $region(Tag)[;] wildcards builds the file name, the folders and the embedded metadata.
--   Use together with "UCS: set project render metadata to $region() wildcards".
-- @about
--   1. Reads a UCS CSV file (separator ; , or tab, auto-detected).
--   2. Matches each row to a region:
--        - by UCS name (CatID_FXName) if every row matches an already tagged region,
--        - otherwise by ORDER (1st row = 1st region on the timeline).
--   3. Writes the tags into the region names. Nothing is rendered.
--
--   Suggested render file name pattern (render preset):
--     $region(Category)[;]/$region(SubCategory)[;]/$region(CatID)[;]$region(UserCategory)[;]_$region(VendorCategory)[;]$region(Explanations)[;]_$author_$region(SourceID)[;]$region(UserData)[;]
--   Optional separators are stored inside the values ("-" before UserCategory, "-" after VendorCategory,
--   "_" before SourceID), so empty fields never leave stray separators.

local proj = 0
local SCRIPT_NAME = "UCS CSV -> Region tags"

------------------------------------------------------------
-- Utilities
------------------------------------------------------------
local function log(s) reaper.ShowConsoleMsg(tostring(s) .. "\n") end

local function trim(s) return (s or ""):match("^%s*(.-)%s*$") end

local function norm_header(h)
  return trim(h):lower():gsub("[%s_%-]", "")
end

local function strip_wav(s)
  return (trim(s):gsub("%.[wW][aA][vV]$", ""))
end

-- Tag values cannot contain ";" (tag separator) nor "=" ; file-name parts cannot contain \ / : * ? " < > |
local function clean_value(v)
  v = trim(v):gsub(";", ","):gsub("=", "-")
  return v
end

local function clean_name_part(v)
  return (clean_value(v):gsub('[\\/:%*%?"<>|]', ""))
end

------------------------------------------------------------
-- CSV reader (handles quotes, ; , tab, UTF-8 BOM)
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

-- Recognized columns (normalized header -> internal key)
local HEADER_ALIASES = {
  filename = "filename", file = "filename",
  category = "category", subcategory = "subcategory", catid = "catid",
  fxname = "fxname", explanations = "fxname",
  usercategory = "usercategory", vendorcategory = "vendorcategory",
  sourceid = "sourceid", userdata = "userdata",
  description = "description", keywords = "keywords", notes = "notes",
  location = "location", microphone = "microphone", mic = "microphone",
  perspective = "perspective", micperspective = "perspective",
  recmedium = "recmedium", recorder = "recmedium",
  library = "library", designer = "designer", creator = "designer",
}

local function load_entries(path)
  local f = io.open(path, "rb")
  if not f then return nil, "Cannot open the file." end
  local text = f:read("*a"); f:close()
  local rows = parse_csv(text)
  if #rows < 2 then return nil, "CSV is empty or has no data rows." end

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
      -- Fill CatID / FXName from "CatID_FXName" file name if missing
      if e.filename then
        local fn = strip_wav(e.filename)
        local cid, fx = fn:match("^([^_%-]+)[^_]*_([^_]+)")
        e.catid = e.catid or cid
        e.fxname = e.fxname or fx
      end
      if not e.catid or not e.fxname then
        return nil, ("Row %d: CatID and FXName are required (or a CatID_FXName file name)."):format(ri)
      end
      entries[#entries + 1] = e
    end
  end
  return entries
end

------------------------------------------------------------
-- Region tags
------------------------------------------------------------
local TAG_ORDER = {
  "Category", "SubCategory", "CatID", "UserCategory", "VendorCategory", "Explanations",
  "SourceID", "UserData", "Description", "Keywords", "Notes", "Location", "Microphone",
  "Perspective", "RecMedium", "Library", "Designer",
}

local function build_tags(e)
  local t = {
    Category       = e.category,
    SubCategory    = e.subcategory,
    CatID          = e.catid,
    UserCategory   = e.usercategory and ("-" .. e.usercategory) or nil,
    VendorCategory = e.vendorcategory and (e.vendorcategory .. "-") or nil,
    Explanations   = e.fxname,
    SourceID       = e.sourceid and ("_" .. e.sourceid) or nil,
    UserData       = e.userdata,
    Description    = e.description,
    Keywords       = e.keywords,
    Notes          = e.notes,
    Location       = e.location,
    Microphone     = e.microphone,
    Perspective    = e.perspective,
    RecMedium      = e.recmedium,
    Library        = e.library,
    Designer       = e.designer,
  }
  local name_parts = { Category = 1, SubCategory = 1, CatID = 1, UserCategory = 1,
                       VendorCategory = 1, Explanations = 1, SourceID = 1, UserData = 1 }
  local out = {}
  for _, k in ipairs(TAG_ORDER) do
    local v = t[k]
    if v and v ~= "" then
      v = name_parts[k] and clean_name_part(v) or clean_value(v)
      out[#out + 1] = k .. "=" .. v .. ";"
    end
  end
  return table.concat(out)
end

local function parse_tags(name)
  local t = {}
  for k, v in (name or ""):gmatch("([%w_]+)=([^;]*);") do t[k] = v end
  return t
end

-- UCS key used to match a CSV row with an already tagged region
local function entry_key(e) return clean_name_part(e.catid) .. "_" .. clean_name_part(e.fxname) end
local function region_key(name)
  local t = parse_tags(name)
  if t.CatID and t.Explanations then return t.CatID .. "_" .. t.Explanations end
  return nil
end

------------------------------------------------------------
-- Regions
------------------------------------------------------------
local function get_regions()
  local regs = {}
  local _, nm, nr = reaper.CountProjectMarkers(proj)
  for i = 0, nm + nr - 1 do
    local _, isrgn, pos, rend, name, idx = reaper.EnumProjectMarkers3(proj, i)
    if isrgn then regs[#regs + 1] = { pos = pos, rend = rend, name = name, idx = idx } end
  end
  table.sort(regs, function(a, b) return a.pos < b.pos end)
  return regs
end

local function match_by_key(entries, regs)
  local bykey = {}
  for _, r in ipairs(regs) do
    local k = region_key(r.name)
    if k then bykey[k] = r end
  end
  local m = {}
  for i, e in ipairs(entries) do
    local r = bykey[entry_key(e)]
    if not r then return nil end
    m[i] = r
  end
  return m
end

------------------------------------------------------------
-- Main
------------------------------------------------------------
local function main()
  reaper.ClearConsole()
  local ok, path = reaper.GetUserFileNameForRead("", "Choose the UCS CSV file", "csv")
  if not ok then return end

  local entries, err = load_entries(path)
  if not entries then reaper.MB(err, SCRIPT_NAME, 0); return end

  local regs = get_regions()
  if #regs == 0 then reaper.MB("No regions in the project.", SCRIPT_NAME, 0); return end

  local matched = match_by_key(entries, regs)
  if matched then
    log(("All CSV rows match already tagged regions (%d): updating tags."):format(#entries))
  else
    if #entries ~= #regs then
      local r = reaper.MB(("The CSV has %d row(s) and the project has %d region(s).\n" ..
        "Regions will be matched in timeline order (extra items are ignored).\n\nContinue?")
        :format(#entries, #regs), SCRIPT_NAME, 1)
      if r ~= 1 then return end
    end
    local n = math.min(#entries, #regs)
    while #entries > n do table.remove(entries) end
    matched = {}
    for i = 1, n do matched[i] = regs[i] end
  end

  reaper.Undo_BeginBlock2(proj)
  for i, e in ipairs(entries) do
    local r = matched[i]
    local tags = build_tags(e)
    log(("Region %d: %s\n    -> %s"):format(r.idx, r.name, tags))
    reaper.SetProjectMarker4(proj, r.idx, true, r.pos, r.rend, tags, 0, 0) -- color 0 = unchanged
  end
  reaper.Undo_EndBlock2(proj, "UCS: write region tags from CSV", -1)

  reaper.MB(("%d region(s) tagged.\n\nRender them with a preset that uses $region(Tag)[;] wildcards\n" ..
    "(file name and metadata). Details in the console."):format(#entries), SCRIPT_NAME, 0)
end

main()
