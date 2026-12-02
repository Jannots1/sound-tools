-- @description UCS: set project render metadata to $region() wildcards (iXML USER / BWF / INFO)
-- @version 1.1
-- @author Jannots1
-- @changelog FXName now reads the Explanations tag (Audiokinetic-style naming); add RECMEDIUM.
-- @about
--   Fills the project render metadata (File > Render > Metadata) with $region(Tag)[;] wildcards,
--   so every region renders with its own UCS metadata through a normal REAPER render.
--
--   The REAPER Metadata dialog only lets you create one iXML USER field by hand;
--   this script creates all of them at once through the API.
--
--   Region names are expected to contain tags separated by ";", for example:
--     Category=METAL;SubCategory=FRICTION;CatID=METLFric;Explanations=Road Sign Gong Mallet Friction;Description=...;Keywords=...;
--
--   Run it once per project, then save the result as a preset in the Metadata dialog if you like.

local proj = 0
local SCRIPT_NAME = "UCS: Setup render metadata wildcards"

local function W(tag) return "$region(" .. tag .. ")[;]" end

-- REAPER metadata ID -> value (wildcard)
local FIELDS = {
  -- iXML USER fields (read by Soundminer)
  { "IXML:USER:CATEGORY",       W("Category") },
  { "IXML:USER:SUBCATEGORY",    W("SubCategory") },
  { "IXML:USER:CATID",          W("CatID") },
  { "IXML:USER:CATEGORYFULL",   W("Category") .. "-" .. W("SubCategory") },
  { "IXML:USER:FXNAME",         W("Explanations") },
  { "IXML:USER:DESCRIPTION",    W("Description") },
  { "IXML:USER:KEYWORDS",       W("Keywords") },
  { "IXML:USER:NOTES",          W("Notes") },
  { "IXML:USER:LOCATION",       W("Location") },
  { "IXML:USER:MICROPHONE",     W("Microphone") },
  { "IXML:USER:MICPERSPECTIVE", W("Perspective") },
  { "IXML:USER:RECMEDIUM",      W("RecMedium") },
  { "IXML:USER:LIBRARY",        W("Library") },
  { "IXML:USER:DESIGNER",       W("Designer") },
  -- BWF (bext)
  { "BWF:Description",          W("Description") },
  -- RIFF INFO
  { "INFO:INAM",                W("Explanations") },
  { "INFO:ICMT",                W("Description") },
  { "INFO:IKEY",                W("Keywords") },
}

local function main()
  reaper.ClearConsole()
  local q = reaper.MB("This sets " .. #FIELDS .. " render metadata fields of the current project\n" ..
    "to $region(Tag)[;] wildcards (existing values for these fields are replaced).\n\nContinue?",
    SCRIPT_NAME, 1)
  if q ~= 1 then return end

  local failed = {}
  for _, f in ipairs(FIELDS) do
    local ok = reaper.GetSetProjectInfo_String(proj, "RENDER_METADATA", f[1] .. "|" .. f[2], true)
    reaper.ShowConsoleMsg((ok and "OK      " or "FAILED  ") .. f[1] .. " = " .. f[2] .. "\n")
    if not ok then failed[#failed + 1] = f[1] end
  end
  reaper.MarkProjectDirty(proj)

  if #failed > 0 then
    reaper.MB("Some fields were rejected by REAPER:\n" .. table.concat(failed, "\n"), SCRIPT_NAME, 0)
  else
    reaper.MB("Done. Check File > Render > Metadata, and make sure \"Embed metadata\" is enabled in the render dialog.",
      SCRIPT_NAME, 0)
  end
end

main()
