-- @description AudioSuite (Pro Tools-style offline processing of selected items)
-- @author Sylvain
-- @version 1.5
-- @changelog Panel docks under the plugin window. Option to keep only the processed take (crop to active take). Show the AUDIOSUITE track during render (item actions skip hidden tracks); fail loudly if Apply/Glue do nothing
-- @about
--   Pro Tools AudioSuite-style window for REAPER.
--   The plugin lives on a hidden track named "AUDIOSUITE" (created on first run).
--   Open its window, tweak it, then:
--     Preview : loops the selected item (or the time selection inside it) through the plugin
--     Bypass  : A/B the plugin while previewing
--     Render  : prints the processed audio as a NEW TAKE on each selected item (no split).
--               With a time selection, only that range is processed (crossfaded into the dry
--               audio, then glued to one file), the rest stays dry. The original take is kept.
--   Options: preview gain, handles (extra source audio around the item for context),
--   edge fade length, mono output.
--   Requires ReaImGui (ReaPack > ReaTeam Extensions).
--   Docking the panel under the plugin window also needs js_ReaScriptAPI.

local SCRIPT_NAME = "AudioSuite"
local EXT = "SJ_AudioSuite"
local AS_TRACK_NAME = "AUDIOSUITE"

if not reaper.APIExists("ImGui_GetBuiltinPath") then
  reaper.MB("This script needs the ReaImGui extension (install it with ReaPack).", SCRIPT_NAME, 0)
  return
end
package.path = reaper.ImGui_GetBuiltinPath() .. "/?.lua"
local ImGui = require "imgui" "0.10"

---------------------------------------------------------------------------
-- Settings (persisted)
---------------------------------------------------------------------------
local function load_num(key, default)
  local v = tonumber(reaper.GetExtState(EXT, key))
  if v == nil then return default end
  return v
end
local function load_bool(key, default)
  local v = reaper.GetExtState(EXT, key)
  if v == "" then return default end
  return v == "1"
end

local opt = {
  use_tsel   = load_bool("use_tsel", true),   -- time selection inside item, else entire item
  mono       = load_bool("mono", false),
  handles    = load_bool("handles", true),
  handle_len = load_num("handle_len", 2.0),   -- seconds
  fade_ms    = load_num("fade_ms", 10.0),
  preview_db = load_num("preview_db", 0.0),
  debug      = load_bool("debug", false),
  dock       = load_bool("dock", true),       -- follow the plugin window
  keep_orig  = load_bool("keep_orig", false), -- false = crop to the processed take
}

local function save_settings()
  reaper.SetExtState(EXT, "use_tsel", opt.use_tsel and "1" or "0", true)
  reaper.SetExtState(EXT, "mono", opt.mono and "1" or "0", true)
  reaper.SetExtState(EXT, "handles", opt.handles and "1" or "0", true)
  reaper.SetExtState(EXT, "handle_len", tostring(opt.handle_len), true)
  reaper.SetExtState(EXT, "fade_ms", tostring(opt.fade_ms), true)
  reaper.SetExtState(EXT, "preview_db", tostring(opt.preview_db), true)
  reaper.SetExtState(EXT, "dock", opt.dock and "1" or "0", true)
  reaper.SetExtState(EXT, "debug", opt.debug and "1" or "0", true)
  reaper.SetExtState(EXT, "keep_orig", opt.keep_orig and "1" or "0", true)
end

local function log(fmt, ...)
  if opt.debug then reaper.ShowConsoleMsg(fmt:format(...) .. "\n") end
end

---------------------------------------------------------------------------
-- AUDIOSUITE track
---------------------------------------------------------------------------
local function find_as_track()
  for i = 0, reaper.CountTracks(0) - 1 do
    local tr = reaper.GetTrack(0, i)
    local _, name = reaper.GetSetMediaTrackInfo_String(tr, "P_NAME", "", false)
    if name == AS_TRACK_NAME then return tr end
  end
end

local function get_as_track(create)
  local tr = find_as_track()
  if tr or not create then return tr end
  reaper.Undo_BeginBlock()
  local idx = reaper.CountTracks(0)
  reaper.InsertTrackAtIndex(idx, true)
  tr = reaper.GetTrack(0, idx)
  reaper.GetSetMediaTrackInfo_String(tr, "P_NAME", AS_TRACK_NAME, true)
  reaper.SetMediaTrackInfo_Value(tr, "B_SHOWINTCP", 0)
  reaper.SetMediaTrackInfo_Value(tr, "B_SHOWINMIXER", 0)
  reaper.TrackList_AdjustWindows(false)
  reaper.Undo_EndBlock("AudioSuite: create AUDIOSUITE track", -1)
  return tr
end

local function fx_list(tr)
  local list = {}
  for i = 0, reaper.TrackFX_GetCount(tr) - 1 do
    local _, name = reaper.TrackFX_GetFXName(tr, i)
    list[#list + 1] = name
  end
  return list
end

local function chain_name(tr)
  local names = {}
  for i = 0, reaper.TrackFX_GetCount(tr) - 1 do
    if reaper.TrackFX_GetEnabled(tr, i) then
      local _, n = reaper.TrackFX_GetFXName(tr, i)
      n = n:gsub("^%w+%d?i?:%s*", ""):gsub("%s*%(.-%)$", "") -- "VST3: Pro-Q 4 (FabFilter)" -> "Pro-Q 4"
      names[#names + 1] = n
    end
  end
  return table.concat(names, "+")
end

---------------------------------------------------------------------------
-- Helpers
---------------------------------------------------------------------------
local EPS = 1e-7

local function selected_items(as_tr)
  local items = {}
  for i = 0, reaper.CountSelectedMediaItems(0) - 1 do
    local it = reaper.GetSelectedMediaItem(0, i)
    if reaper.GetMediaItemTrack(it) ~= as_tr and reaper.GetActiveTake(it) then
      items[#items + 1] = it
    end
  end
  return items
end

-- Returns start, end of the range to process inside the item, and whether it is the whole item.
local function item_range(item)
  local pos = reaper.GetMediaItemInfo_Value(item, "D_POSITION")
  local len = reaper.GetMediaItemInfo_Value(item, "D_LENGTH")
  local s, e = pos, pos + len
  if opt.use_tsel then
    local ts, te = reaper.GetSet_LoopTimeRange2(0, false, false, 0, 0, false)
    if te - ts > EPS and ts < pos + len and te > pos then
      s, e = math.max(pos, ts), math.min(pos + len, te)
    end
  end
  local whole = (s <= pos + EPS) and (e >= pos + len - EPS)
  return s, e, whole
end

-- Copies the item onto the AUDIOSUITE track, optionally extended by handles.
-- Returns the temp item and the left handle actually used (seconds).
local function make_temp_item(item, as_tr, handle)
  local _, chunk = reaper.GetItemStateChunk(item, "", false)
  chunk = chunk:gsub("\n%s*IGUID [^\n]*", ""):gsub("\n%s*GUID [^\n]*", ""):gsub("\n%s*FXID [^\n]*", "")
  local tmp = reaper.AddMediaItemToTrack(as_tr)
  reaper.SetItemStateChunk(tmp, chunk, false)

  -- Neutral item: item volume and fades stay on the original item, not in the render
  reaper.SetMediaItemInfo_Value(tmp, "D_VOL", 1)
  reaper.SetMediaItemInfo_Value(tmp, "B_MUTE", 0)
  reaper.SetMediaItemInfo_Value(tmp, "D_FADEINLEN", 0)
  reaper.SetMediaItemInfo_Value(tmp, "D_FADEOUTLEN", 0)
  reaper.SetMediaItemInfo_Value(tmp, "D_FADEINLEN_AUTO", 0)
  reaper.SetMediaItemInfo_Value(tmp, "D_FADEOUTLEN_AUTO", 0)

  local hL, hR = 0, 0
  local take = reaper.GetActiveTake(tmp)
  if handle > 0 and take and reaper.GetMediaItemInfo_Value(tmp, "B_LOOPSRC") == 0 then
    local pos   = reaper.GetMediaItemInfo_Value(tmp, "D_POSITION")
    local len   = reaper.GetMediaItemInfo_Value(tmp, "D_LENGTH")
    local offs  = reaper.GetMediaItemTakeInfo_Value(take, "D_STARTOFFS")
    local rate  = reaper.GetMediaItemTakeInfo_Value(take, "D_PLAYRATE")
    local src   = reaper.GetMediaItemTake_Source(take)
    local srclen, isQN = reaper.GetMediaSourceLength(src)
    if not isQN and rate > 0 then
      hL = math.max(0, math.min(handle, offs / rate, pos))
      hR = math.max(0, math.min(handle, (srclen - offs) / rate - len))
      reaper.SetMediaItemInfo_Value(tmp, "D_POSITION", pos - hL)
      reaper.SetMediaItemInfo_Value(tmp, "D_LENGTH", len + hL + hR)
      reaper.SetMediaItemTakeInfo_Value(take, "D_STARTOFFS", offs - hL * rate)
    end
  end
  return tmp, hL
end

local function delete_item(item)
  if item and reaper.ValidatePtr2(0, item, "MediaItem*") then
    reaper.DeleteTrackMediaItem(reaper.GetMediaItemTrack(item), item)
  end
end

---------------------------------------------------------------------------
-- Preview
---------------------------------------------------------------------------
local preview = nil -- state table while previewing

local function stop_preview()
  if not preview then return end
  local p = preview
  preview = nil
  reaper.OnStopButton()
  reaper.PreventUIRefresh(1)
  delete_item(p.tmp)
  for tr, solo in pairs(p.solos) do
    if reaper.ValidatePtr2(0, tr, "MediaTrack*") then
      reaper.SetMediaTrackInfo_Value(tr, "I_SOLO", solo)
    end
  end
  if reaper.ValidatePtr2(0, p.as_tr, "MediaTrack*") then
    reaper.SetMediaTrackInfo_Value(p.as_tr, "D_VOL", p.as_vol)
  end
  reaper.GetSet_LoopTimeRange2(0, true, true, p.loop_s, p.loop_e, false)
  reaper.GetSetRepeat(p.repeat_state)
  reaper.SetEditCurPos(p.cursor, false, false)
  reaper.PreventUIRefresh(-1)
  reaper.UpdateArrange()
end

local function start_preview(as_tr)
  local items = selected_items(as_tr)
  if #items == 0 then return "Select an item first." end
  if reaper.TrackFX_GetCount(as_tr) == 0 then return "Add a plugin to the AUDIOSUITE track first." end
  local item = items[1]
  local s, e = item_range(item)

  local p = { as_tr = as_tr, solos = {} }
  p.loop_s, p.loop_e = reaper.GetSet_LoopTimeRange2(0, false, true, 0, 0, false)
  p.repeat_state = reaper.GetSetRepeat(-1)
  p.cursor = reaper.GetCursorPosition()
  p.as_vol = reaper.GetMediaTrackInfo_Value(as_tr, "D_VOL")

  reaper.PreventUIRefresh(1)
  for i = 0, reaper.CountTracks(0) - 1 do
    local tr = reaper.GetTrack(0, i)
    p.solos[tr] = reaper.GetMediaTrackInfo_Value(tr, "I_SOLO")
    reaper.SetMediaTrackInfo_Value(tr, "I_SOLO", 0)
  end
  p.tmp = make_temp_item(item, as_tr, 0)
  reaper.SetMediaTrackInfo_Value(as_tr, "I_SOLO", 1)
  reaper.SetMediaTrackInfo_Value(as_tr, "D_VOL", 10 ^ (opt.preview_db / 20))
  reaper.GetSet_LoopTimeRange2(0, true, true, s, e, false)
  reaper.GetSetRepeat(1)
  reaper.SetEditCurPos(s, false, false)
  reaper.PreventUIRefresh(-1)
  reaper.UpdateArrange()

  p.started = reaper.time_precise()
  preview = p
  reaper.OnPlayButton()
end

---------------------------------------------------------------------------
-- Render
---------------------------------------------------------------------------
-- Look actions up by their exact name (safer than hard-coded command IDs)
local action_cache = {}
local function find_action(name)
  if action_cache[name] then return action_cache[name] end
  local sec = reaper.SectionFromUniqueID(0)
  local i = 0
  while true do
    local cmd, n = reaper.kbd_enumerateActions(sec, i)
    if not cmd or cmd == 0 then break end
    if n == name then action_cache[name] = cmd; return cmd end
    i = i + 1
  end
end

local function trim_item(it, new_pos, new_end)
  local pos  = reaper.GetMediaItemInfo_Value(it, "D_POSITION")
  local take = reaper.GetActiveTake(it)
  local rate = reaper.GetMediaItemTakeInfo_Value(take, "D_PLAYRATE")
  local offs = reaper.GetMediaItemTakeInfo_Value(take, "D_STARTOFFS")
  reaper.SetMediaItemTakeInfo_Value(take, "D_STARTOFFS", offs + (new_pos - pos) * rate)
  reaper.SetMediaItemInfo_Value(it, "D_POSITION", new_pos)
  reaper.SetMediaItemInfo_Value(it, "D_LENGTH", new_end - new_pos)
end

local function select_only(list)
  reaper.SelectAllMediaItems(0, false)
  for _, it in ipairs(list) do reaper.SetMediaItemSelected(it, true) end
end

local function render_item(item, as_tr, rng, acts, label)
  local pos = reaper.GetMediaItemInfo_Value(item, "D_POSITION")
  local len = reaper.GetMediaItemInfo_Value(item, "D_LENGTH")
  local s, e, whole = rng[1], rng[2], rng[3]
  if e - s <= EPS then return end
  local H = opt.handles and opt.handle_len or 0

  local temps = {}
  local ok, err = pcall(function()
    -- 1) whole item (+ handles) through the plugin
    local proc, hL = make_temp_item(item, as_tr, H)
    temps[#temps + 1] = proc
    local t0 = reaper.GetMediaItemInfo_Value(proc, "D_POSITION")
    local t1 = t0 + reaper.GetMediaItemInfo_Value(proc, "D_LENGTH")
    select_only({ proc })
    local tk0 = reaper.GetActiveTake(proc)
    log("  temp item: %.3f -> %.3f s, %d take(s), active take file: %s", t0, t1,
        reaper.GetMediaItemNumTakes(proc), tk0 and reaper.GetMediaSourceFileName(reaper.GetMediaItemTake_Source(tk0)) or "?")
    reaper.Main_OnCommand(acts.apply, 0)
    local tk1 = reaper.GetActiveTake(proc)
    log("  after Apply: %d take(s), active take file: %s", reaper.GetMediaItemNumTakes(proc),
        tk1 and reaper.GetMediaSourceFileName(reaper.GetMediaItemTake_Source(tk1)) or "?")
    if tk1 == tk0 then error("\"Apply track/take FX\" did not create a new take on the temp item") end
    local result = proc

    -- 2) range only: dry | processed | dry with crossfades, glued into one file
    if not whole then
      local f = math.min(opt.fade_ms / 1000, (e - s) / 2)
      local at_start, at_end = s <= pos + EPS, e >= pos + len - EPS
      local pieces = { proc }
      trim_item(proc, at_start and t0 or s, at_end and t1 or e)
      if not at_start then
        local dl = make_temp_item(item, as_tr, H)
        temps[#temps + 1] = dl
        trim_item(dl, t0, s + f)
        reaper.SetMediaItemInfo_Value(dl, "D_FADEOUTLEN", f)
        reaper.SetMediaItemInfo_Value(proc, "D_FADEINLEN", f)
        pieces[#pieces + 1] = dl
      end
      if not at_end then
        local dr = make_temp_item(item, as_tr, H)
        temps[#temps + 1] = dr
        trim_item(dr, e - f, t1)
        reaper.SetMediaItemInfo_Value(dr, "D_FADEINLEN", f)
        reaper.SetMediaItemInfo_Value(proc, "D_FADEOUTLEN", f)
        pieces[#pieces + 1] = dr
      end
      select_only(pieces)
      reaper.SetMediaTrackInfo_Value(as_tr, "I_FXEN", 0) -- glue must not run the plugin again
      reaper.Main_OnCommand(acts.glue, 0)
      reaper.SetMediaTrackInfo_Value(as_tr, "I_FXEN", 1)
      result = reaper.GetSelectedMediaItem(0, 0)
      if result == proc or (#pieces > 1 and reaper.ValidatePtr2(0, proc, "MediaItem*")) then
        error("\"Glue items\" did not glue the pieces")
      end
      log("  glued %d piece(s), range %.3f -> %.3f s, fade %.0f ms", #pieces, s, e, f * 1000)
      if not result then error("glue produced no item") end
      temps[#temps + 1] = result
      local gpos = reaper.GetMediaItemInfo_Value(result, "D_POSITION")
      hL = pos - gpos
    end

    -- 3) add the rendered file as a new take on the original item
    local rtake = reaper.GetActiveTake(result)
    local fn = rtake and reaper.GetMediaSourceFileName(reaper.GetMediaItemTake_Source(rtake)) or ""
    if fn == "" then error("render produced no file") end
    log("  new take file: %s (offset %.3f s)", fn, hL)

    local orig = reaper.GetActiveTake(item)
    local _, oname = reaper.GetSetMediaItemTakeInfo_String(orig, "P_NAME", "", false)
    local nt = reaper.AddTakeToMediaItem(item)
    reaper.SetMediaItemTake_Source(nt, reaper.PCM_Source_CreateFromFile(fn))
    reaper.SetMediaItemTakeInfo_Value(nt, "D_STARTOFFS", hL)
    reaper.SetMediaItemTakeInfo_Value(nt, "D_PLAYRATE", 1)
    reaper.GetSetMediaItemTakeInfo_String(nt, "P_NAME", oname .. " [AS " .. label .. "]", true)
    reaper.SetActiveTake(nt)
    reaper.UpdateItemInProject(item)
  end)
  reaper.SetMediaTrackInfo_Value(as_tr, "I_FXEN", 1)
  if opt.debug then
    local kept = 0
    for _, it in ipairs(temps) do
      if reaper.ValidatePtr2(0, it, "MediaItem*") then kept = kept + 1 end
    end
    log("  DEBUG: %d temp item(s) kept on the AUDIOSUITE track (now shown) - delete them after checking", kept)
    reaper.SetMediaTrackInfo_Value(as_tr, "B_SHOWINTCP", 1)
    reaper.TrackList_AdjustWindows(false)
  else
    for _, it in ipairs(temps) do delete_item(it) end
  end
  if not ok then error(err, 0) end
end

local function render(as_tr)
  stop_preview()
  if reaper.TrackFX_GetCount(as_tr) == 0 then return "Add a plugin to the AUDIOSUITE track first." end
  if reaper.GetMediaTrackInfo_Value(as_tr, "I_FXEN") == 0 then return "Bypass is on: turn it off to render." end
  local items = selected_items(as_tr)
  if #items == 0 then return "Select one or more items." end

  local acts = {
    apply = find_action(opt.mono and "Item: Apply track/take FX to items (mono output)"
                                  or "Item: Apply track/take FX to items"),
    glue  = find_action("Item: Glue items, ignoring time selection") or find_action("Item: Glue items"),
  }
  if not acts.apply then return "Could not find the action \"Item: Apply track/take FX to items\"." end
  if not acts.glue then return "Could not find the action \"Item: Glue items\"." end
  acts.crop = find_action("Take: Crop to active take in items")
  if not opt.keep_orig and not acts.crop then
    return "Could not find the action \"Take: Crop to active take in items\"."
  end

  -- Ranges are read before anything changes the time selection
  local ranges = {}
  for i, item in ipairs(items) do ranges[i] = { item_range(item) } end
  local ts, te = reaper.GetSet_LoopTimeRange2(0, false, false, 0, 0, false)

  local label = chain_name(as_tr)
  if opt.debug then
    reaper.ClearConsole()
    local sec = reaper.SectionFromUniqueID(0)
    log("=== AudioSuite render ===")
    log("apply action %d: %s", acts.apply, reaper.kbd_getTextFromCmd(acts.apply, sec))
    log("glue  action %d: %s", acts.glue, reaper.kbd_getTextFromCmd(acts.glue, sec))
    log("AUDIOSUITE track: FX enabled=%d, vol=%.3f, mute=%d, channels=%d",
        reaper.GetMediaTrackInfo_Value(as_tr, "I_FXEN"), reaper.GetMediaTrackInfo_Value(as_tr, "D_VOL"),
        reaper.GetMediaTrackInfo_Value(as_tr, "B_MUTE"), reaper.GetMediaTrackInfo_Value(as_tr, "I_NCHAN"))
    for fx = 0, reaper.TrackFX_GetCount(as_tr) - 1 do
      local _, n = reaper.TrackFX_GetFXName(as_tr, fx)
      local wet = reaper.TrackFX_GetParamFromIdent(as_tr, fx, ":wet")
      local env = wet >= 0 and reaper.GetFXEnvelope(as_tr, fx, wet, false) or nil
      log("  FX %d: %s | enabled=%s | wet=%.2f | wet envelope: %s", fx, n,
          tostring(reaper.TrackFX_GetEnabled(as_tr, fx)),
          wet >= 0 and reaper.TrackFX_GetParamNormalized(as_tr, fx, wet) or -1,
          env and (reaper.CountEnvelopePoints(env) .. " point(s)") or "none")
    end
    for i, it in ipairs(items) do
      local r = ranges[i]
      log("item %d: range %.3f -> %.3f s, whole=%s", i, r[1], r[2], tostring(r[3]))
    end
  end
  local as_vol = reaper.GetMediaTrackInfo_Value(as_tr, "D_VOL")
  reaper.SetMediaTrackInfo_Value(as_tr, "D_VOL", 1)

  reaper.Undo_BeginBlock()
  reaper.PreventUIRefresh(1)
  reaper.GetSet_LoopTimeRange2(0, true, false, 0, 0, false) -- so glue never limits itself to it
  -- Item actions ignore items on hidden tracks: show the AUDIOSUITE track while rendering
  local was_shown = reaper.GetMediaTrackInfo_Value(as_tr, "B_SHOWINTCP")
  reaper.SetMediaTrackInfo_Value(as_tr, "B_SHOWINTCP", 1)
  reaper.TrackList_AdjustWindows(false)
  local ok, err = pcall(function()
    for i, item in ipairs(items) do render_item(item, as_tr, ranges[i], acts, label) end
  end)
  reaper.GetSet_LoopTimeRange2(0, true, false, ts, te, false)
  if not opt.debug then reaper.SetMediaTrackInfo_Value(as_tr, "B_SHOWINTCP", was_shown) end
  reaper.TrackList_AdjustWindows(false)
  reaper.SelectAllMediaItems(0, false)
  for _, item in ipairs(items) do
    if reaper.ValidatePtr2(0, item, "MediaItem*") then reaper.SetMediaItemSelected(item, true) end
  end
  if ok and not opt.keep_orig then reaper.Main_OnCommand(acts.crop, 0) end -- keep only the processed take
  reaper.SetMediaTrackInfo_Value(as_tr, "D_VOL", as_vol)
  reaper.PreventUIRefresh(-1)
  reaper.UpdateArrange()
  reaper.Undo_EndBlock("AudioSuite: render " .. label, -1)
  if not ok then return "Render failed: " .. tostring(err) end
  return ("Rendered %d item(s) with %s."):format(#items, label)
end

---------------------------------------------------------------------------
-- UI
---------------------------------------------------------------------------
local ctx = ImGui.CreateContext(SCRIPT_NAME)
local status = ""
local selected_fx = 0
local close_requested = false
local docked = false      -- true while the panel is attached to a plugin window
local panel_h = 120       -- panel height measured on the previous frame
local HAS_JS = reaper.APIExists("JS_Window_GetClientRect")
local MIN_DOCK_W = 600    -- narrower plugins: the panel sticks out on the right

local COL_ON   = 0x3C8DD9FF -- blue (Pro Tools style)
local COL_BYP  = 0xD9A13CFF -- amber
local COL_PREV = 0x3CB371FF -- green

local function colored_button(label, active, col, w)
  if active then
    ImGui.PushStyleColor(ctx, ImGui.Col_Button, col)
    ImGui.PushStyleColor(ctx, ImGui.Col_ButtonHovered, col)
  end
  local pressed = ImGui.Button(ctx, label, w or 0, 0)
  if active then ImGui.PopStyleColor(ctx, 2) end
  return pressed
end

-- Floating window of the selected plugin, or of any other plugin on the track
local function plugin_window(as_tr)
  local hwnd = reaper.TrackFX_GetFloatingWindow(as_tr, selected_fx)
  if hwnd then return hwnd end
  for fx = 0, reaper.TrackFX_GetCount(as_tr) - 1 do
    hwnd = reaper.TrackFX_GetFloatingWindow(as_tr, fx)
    if hwnd then return hwnd end
  end
end

-- Returns x, y, width for the panel (ReaImGui coordinates), or nil if there is nothing to dock to.
-- The client rect is used because Windows adds an invisible border to the full window rect.
local function dock_position()
  if not (opt.dock and HAS_JS) then return end
  local as_tr = find_as_track()
  local hwnd = as_tr and plugin_window(as_tr)
  if not hwnd or not reaper.JS_Window_IsVisible(hwnd) then return end
  local ok, l, t, r, b = reaper.JS_Window_GetClientRect(hwnd)
  local ok2, _, wt = reaper.JS_Window_GetRect(hwnd)
  if not ok or not ok2 or r - l < 50 or math.abs(b - t) < 20 then return end -- minimized

  local _, st, _, sb = reaper.my_getViewport(0, 0, 0, 0, l, t, r, b, true)
  local x, y     = ImGui.PointConvertNative(ctx, l, b)
  local x2       = ImGui.PointConvertNative(ctx, r, b)
  local _, top   = ImGui.PointConvertNative(ctx, l, wt)
  local _, s_top = ImGui.PointConvertNative(ctx, l, st)
  local _, s_bot = ImGui.PointConvertNative(ctx, l, sb)

  if y + panel_h > s_bot then               -- no room below:
    if top - panel_h >= s_top then
      y = top - panel_h                     -- go above the plugin
    else
      y = s_bot - panel_h                   -- or overlap its bottom edge
    end
  end
  return x, y, math.max(x2 - x, MIN_DOCK_W)
end

local function draw()
  local as_tr = get_as_track(false)
  if not as_tr then
    ImGui.TextWrapped(ctx, "No AUDIOSUITE track in this project.")
    if ImGui.Button(ctx, "Create AUDIOSUITE track") then
      as_tr = get_as_track(true)
      reaper.TrackFX_Show(as_tr, 0, 1)
    end
    return
  end

  -- Plugin selection
  local fxs = fx_list(as_tr)
  if selected_fx >= #fxs then selected_fx = 0 end
  ImGui.SetNextItemWidth(ctx, 260)
  if ImGui.BeginCombo(ctx, "##plugin", fxs[selected_fx + 1] or "(no plugin)") then
    for i, name in ipairs(fxs) do
      if ImGui.Selectable(ctx, name, selected_fx == i - 1) then
        selected_fx = i - 1
        reaper.TrackFX_Show(as_tr, selected_fx, 3)
      end
    end
    ImGui.EndCombo(ctx)
  end
  ImGui.SameLine(ctx)
  if ImGui.Button(ctx, "Open") and #fxs > 0 then reaper.TrackFX_Show(as_tr, selected_fx, 3) end
  ImGui.SameLine(ctx)
  if ImGui.Button(ctx, "FX chain...") then reaper.TrackFX_Show(as_tr, selected_fx, 1) end
  if HAS_JS then
    ImGui.SameLine(ctx)
    local dc
    dc, opt.dock = ImGui.Checkbox(ctx, "Dock", opt.dock)
    if dc then save_settings() end
    if ImGui.IsItemHovered(ctx) then ImGui.SetTooltip(ctx, "Keep this panel attached under the plugin window") end
  end
  if docked then -- no title bar while docked, so offer a close button
    ImGui.SameLine(ctx)
    if ImGui.Button(ctx, "Close") then close_requested = true end
  end
  if #fxs > 1 then
    ImGui.TextDisabled(ctx, "All enabled FX on the AUDIOSUITE track are rendered, in chain order.")
  end

  -- Range / options
  local changed = false
  if ImGui.RadioButton(ctx, "Time selection in item", opt.use_tsel) then opt.use_tsel = true; changed = true end
  ImGui.SameLine(ctx)
  if ImGui.RadioButton(ctx, "Entire item", not opt.use_tsel) then opt.use_tsel = false; changed = true end

  local c
  c, opt.mono = ImGui.Checkbox(ctx, "Mono output", opt.mono); changed = changed or c
  ImGui.SameLine(ctx)
  c, opt.keep_orig = ImGui.Checkbox(ctx, "Keep original take", opt.keep_orig); changed = changed or c
  if ImGui.IsItemHovered(ctx) then
    ImGui.SetTooltip(ctx, "Off: the processed take replaces the original (crop to active take)")
  end
  ImGui.SameLine(ctx)
  c, opt.debug = ImGui.Checkbox(ctx, "Debug", opt.debug); changed = changed or c
  ImGui.SameLine(ctx)
  ImGui.SetNextItemWidth(ctx, 90)
  c, opt.fade_ms = ImGui.InputDouble(ctx, "Edge fades (ms)", opt.fade_ms, 1, 10, "%.0f"); changed = changed or c
  opt.fade_ms = math.max(0, opt.fade_ms)

  ImGui.Separator(ctx)

  -- Bottom bar: Preview | Bypass | gain ...... Handles | length | Render
  local fx_on = reaper.GetMediaTrackInfo_Value(as_tr, "I_FXEN") == 1
  if colored_button(preview and "Stop" or "Preview", preview ~= nil, COL_PREV, 70) then
    if preview then stop_preview() else status = start_preview(as_tr) or "" end
  end
  ImGui.SameLine(ctx)
  if colored_button("BYPASS", not fx_on, COL_BYP, 70) then
    reaper.SetMediaTrackInfo_Value(as_tr, "I_FXEN", fx_on and 0 or 1)
  end
  ImGui.SameLine(ctx)
  ImGui.SetNextItemWidth(ctx, 110)
  c, opt.preview_db = ImGui.SliderDouble(ctx, "##gain", opt.preview_db, -24, 12, "%.1f dB")
  if c then
    changed = true
    if preview then reaper.SetMediaTrackInfo_Value(as_tr, "D_VOL", 10 ^ (opt.preview_db / 20)) end
  end
  if ImGui.IsItemHovered(ctx) then ImGui.SetTooltip(ctx, "Preview gain (not applied to the render)") end

  -- Right-aligned group, as in Pro Tools
  ImGui.SameLine(ctx)
  ImGui.SetCursorPosX(ctx, math.max(ImGui.GetCursorPosX(ctx), ImGui.GetWindowWidth(ctx) - 219))
  if colored_button("HANDLES", opt.handles, COL_ON, 70) then opt.handles = not opt.handles; changed = true end
  if ImGui.IsItemHovered(ctx) then
    ImGui.SetTooltip(ctx, "Feed extra source audio before/after the item to the plugin (context for reverbs, de-clickers...)")
  end
  ImGui.SameLine(ctx)
  ImGui.SetNextItemWidth(ctx, 55)
  c, opt.handle_len = ImGui.InputDouble(ctx, "##hlen", opt.handle_len, 0, 0, "%.2f"); changed = changed or c
  opt.handle_len = math.max(0, opt.handle_len)
  ImGui.SameLine(ctx)
  if colored_button("Render", true, COL_ON, 70) then status = render(as_tr) or "" end

  if status ~= "" then ImGui.TextWrapped(ctx, status) end
  if changed then save_settings() end
end

local function loop()
  -- End the preview if the user stopped transport manually
  if preview and reaper.time_precise() - preview.started > 0.3 and reaper.GetPlayState() & 1 == 0 then
    stop_preview()
  end

  local flags = ImGui.WindowFlags_None
  local x, y, w = dock_position()
  docked = x ~= nil
  if docked then
    ImGui.SetNextWindowPos(ctx, x, y, ImGui.Cond_Always)
    ImGui.SetNextWindowSize(ctx, w, 0, ImGui.Cond_Always) -- height 0 = fit content
    flags = ImGui.WindowFlags_NoTitleBar | ImGui.WindowFlags_NoResize |
            ImGui.WindowFlags_NoMove | ImGui.WindowFlags_NoDocking
  else
    ImGui.SetNextWindowSize(ctx, 620, 150, ImGui.Cond_FirstUseEver)
  end

  local visible, open = ImGui.Begin(ctx, SCRIPT_NAME, true, flags)
  if visible then
    draw()
    panel_h = ImGui.GetWindowHeight(ctx)
    ImGui.End(ctx)
  end
  if open and not close_requested then reaper.defer(loop) end
end

reaper.atexit(stop_preview)
reaper.defer(loop)
