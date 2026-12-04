-- @description SoundRef: Start capture
-- @author Jannots1
-- @version 1.0
-- @noindex
-- @about
--   Opens the SoundRef capture window (OBS recording of the Unreal window,
--   then a new REAPER project with the video on the VIDEO track).
--   Runs SoundRef_Capture.exe if it is installed next to this script
--   (no Python needed), otherwise SoundRef_Capture.bat (needs Python 3.10+).
--   Installed by ReaPack with "SoundRef_Import_Reference_Video.lua".

local dir = debug.getinfo(1, "S").source:match("@?(.*[/\\])") or ""

local function exists(path)
  local f = io.open(path, "rb")
  if f then f:close() return true end
  return false
end

local launcher
for _, name in ipairs({ "SoundRef_Capture.exe", "SoundRef_Capture.bat" }) do
  if exists(dir .. name) then launcher = dir .. name break end
end

if not launcher then
  reaper.MB("SoundRef_Capture.exe or SoundRef_Capture.bat was not found in:\n" .. dir ..
    "\n\nReinstall the SoundRef package with ReaPack (Extensions > ReaPack > Browse packages).",
    "SoundRef: Start capture", 0)
  return
end

-- Tell the tool which REAPER to use, so it never has to guess.
local args = string.format(' --reaper-exe "%s" --reaper-resource "%s"',
  reaper.GetExePath() .. "\\reaper.exe", reaper.GetResourcePath())

-- -1 = do not wait. The .bat goes through cmd /s /c ""launcher" args" to keep the quotes intact.
if launcher:lower():match("%.exe$") then
  reaper.ExecProcess('"' .. launcher .. '"' .. args, -1)
else
  reaper.ExecProcess('cmd.exe /s /c ""' .. launcher .. '"' .. args .. '"', -1)
end
