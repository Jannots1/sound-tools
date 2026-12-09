-- @description Close all FX windows (floating plugin windows and FX chains)
-- @about
--   Closes every open plugin window in the project:
--   - floating FX windows and FX chain windows on all tracks and the master
--   - input (record) FX windows on all tracks
--   - monitoring FX windows on the master
--   - take FX windows and take FX chains on all items
--   Assign it to a shortcut or toolbar button for one-click cleanup.

local function close_track_fx(track)
  local closed = 0

  -- Normal track FX
  for fx = 0, reaper.TrackFX_GetCount(track) - 1 do
    if reaper.TrackFX_GetFloatingWindow(track, fx) then
      reaper.TrackFX_Show(track, fx, 2) -- 2 = hide floating window
      closed = closed + 1
    end
  end

  -- Input FX (on the master track these are the monitoring FX)
  for i = 0, reaper.TrackFX_GetRecCount(track) - 1 do
    local fx = 0x1000000 + i
    if reaper.TrackFX_GetFloatingWindow(track, fx) then
      reaper.TrackFX_Show(track, fx, 2)
      closed = closed + 1
    end
  end

  -- FX chain window (track FX chain and input FX chain)
  if reaper.TrackFX_GetChainVisible(track) ~= -1 then
    reaper.TrackFX_Show(track, 0, 0) -- 0 = hide chain
    closed = closed + 1
  end
  if reaper.TrackFX_GetRecChainVisible(track) ~= -1 then
    reaper.TrackFX_Show(track, 0x1000000, 0)
    closed = closed + 1
  end

  return closed
end

local function close_take_fx(take)
  local closed = 0
  for fx = 0, reaper.TakeFX_GetCount(take) - 1 do
    if reaper.TakeFX_GetFloatingWindow(take, fx) then
      reaper.TakeFX_Show(take, fx, 2)
      closed = closed + 1
    end
  end
  if reaper.TakeFX_GetChainVisible(take) ~= -1 then
    reaper.TakeFX_Show(take, 0, 0)
    closed = closed + 1
  end
  return closed
end

local function main()
  local closed = 0

  closed = closed + close_track_fx(reaper.GetMasterTrack(0))

  for t = 0, reaper.CountTracks(0) - 1 do
    closed = closed + close_track_fx(reaper.GetTrack(0, t))
  end

  for i = 0, reaper.CountMediaItems(0) - 1 do
    local item = reaper.GetMediaItem(0, i)
    for k = 0, reaper.CountTakes(item) - 1 do
      local take = reaper.GetTake(item, k)
      if take then
        closed = closed + close_take_fx(take)
      end
    end
  end

  return closed
end

reaper.PreventUIRefresh(1)
main()
reaper.PreventUIRefresh(-1)
reaper.defer(function() end) -- no undo point
