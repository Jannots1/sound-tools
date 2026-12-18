-- @description Pitch Contour Transfer (pitch, volume, LPF and HPF of a reference voice -> target items)
-- @author Sylvain
-- @version 1.4
-- @changelog Filters are written to FabFilter Pro-Q 4 instead of ReaEQ (existing curves are converted); dynamic 3-band EQ; spectrum compared at the same moment. 1.3: pitch detection: no more octave drops on creaky voices, automatic range, 5 ms analysis, lighter smoothing
-- @about
--   Measures curves on a reference voice item and writes them as editable envelopes on one or
--   several target items (e.g. a robot voice):
--     Pitch    : take pitch envelope, or pitch parameter of a plugin on the target's track
--                (Little AlterBoy, SoundShifter Pitch, ReaPitch...)
--     Volume   : take volume envelope
--     LPF, HPF : High Cut and Low Cut of a FabFilter Pro-Q 4 named "Contour Filters", added to
--                the target's track
--     EQ       : gain of three bells of the same Pro-Q 4, at fixed frequencies
--   One click: select the reference and the target item(s), then "Transfer selected items".
--   Pitch detection: YIN candidates + best path through the whole item (Viterbi).
--   Filters: at each moment, the LPF and HPF that bring the average spectrum of the target
--   closest to the spectrum of the reference.
--   Requires ReaImGui (ReaPack > ReaTeam Extensions), and Pro-Q 4 for the filters and the EQ.

local SCRIPT_NAME = "Pitch Contour Transfer"
local EXT = "SJ_PitchContour"

---------------------------------------------------------------------------
-- Settings (persisted)
---------------------------------------------------------------------------
local DEFAULTS = {
  threshold = 0.35,  -- confidence: cost of calling a frame unvoiced (higher = accepts more)
  gate_db   = -45,   -- frames this far below the loudest one are ignored
  smooth_ms = 10,
  scale_pct = 100,
  max_dev   = 12,    -- semitones
  base_st   = 0,
  absolute  = false, -- false: target keeps its own pitch, true: target takes the reference pitch
  avg_hz    = 0,     -- 0 = measured
  fmin      = 65,
  fmax      = 500,
  auto_range = true, -- narrow the search to the range really used by each voice
  tolerance = 0.04,  -- envelope simplification, semitones
  align     = 1,     -- 1 project time, 2 item starts, 3 fit speech start/end
  nudge_ms  = 0,     -- positive = curve later
  output    = 1,     -- 1 take pitch envelope, 2 plugin parameter
  soloist   = true,  -- set the elastique Soloist pitch mode on the target items
  unit      = 1,     -- 1 = auto, see UNITS
  man_lo    = -12,   -- manual calibration of the plugin parameter
  man_hi    = 12,
  do_pitch  = true,
  do_volume = true,
  do_lpf    = true,
  do_hpf    = true,
  vol_pct   = 100,
  vol_smooth = 40,   -- ms
  vol_cut   = 24,    -- dB, deepest attenuation
  vol_boost = 6,     -- dB
  vol_match = false, -- false: added to the target's own dynamics, true: replaces them
  tone_match = true, -- filters and EQ compare the reference with the target: true = at the same moment,
                     -- false = with its average tone
  filt_pct  = 100,
  filt_smooth = 100, -- ms
  lp_min    = 1000,  -- Hz, the low-pass never closes below
  hp_max    = 500,   -- Hz, the high-pass never opens above
  do_eq     = true,
  eq_pct    = 100,
  eq_smooth = 60,    -- ms
  eq_f1 = 250, eq_f2 = 1000, eq_f3 = 4000, -- Hz, fixed centre of each band
  eq_r1 = 12, eq_r2 = 12, eq_r3 = 12,      -- dB, largest boost or cut of each band
}
local opt = {}
for k, d in pairs(DEFAULTS) do
  local v = reaper.GetExtState(EXT, k)
  if v == "" then opt[k] = d
  elseif type(d) == "boolean" then opt[k] = v == "1"
  else opt[k] = tonumber(v) or d end
end
-- 1.3: finer defaults, also for those who never changed the old ones.
if reaper.GetExtState(EXT, "version") == "" then
  if opt.smooth_ms == 30 then opt.smooth_ms = DEFAULTS.smooth_ms end
  if opt.tolerance == 0.08 then opt.tolerance = DEFAULTS.tolerance end
end
local function save_settings()
  reaper.SetExtState(EXT, "version", "1.3", true)
  for k in pairs(DEFAULTS) do
    local v = opt[k]
    if type(v) == "boolean" then v = v and "1" or "0" end
    reaper.SetExtState(EXT, k, tostring(v), true)
  end
end

---------------------------------------------------------------------------
-- Pitch detection
---------------------------------------------------------------------------
local SR, HOP = 12000, 60       -- analysis rate, 5 ms hop
local HOP_S = HOP / SR
local WIN = 300                 -- 25 ms
local LN2 = math.log(2)
local function log2(x) return math.log(x) / LN2 end
local function st_of(hz) return 69 + 12 * log2(hz / 440) end
local function hz_of(st) return 440 * 2 ^ ((st - 69) / 12) end
local function clamp(x, a, b) return x < a and a or x > b and b or x end
local function db(x) return 20 * math.log(math.max(x, 1e-9), 10) end

-- Runs fn with the take's own pitch and volume envelopes bypassed (the ones this script writes).
local function without_envelopes(take, fn)
  local off = {}
  for _, name in ipairs({ "Pitch", "Volume" }) do
    local env = reaper.GetTakeEnvelopeByName(take, name)
    if env then
      local _, a = reaper.GetSetEnvelopeInfo_String(env, "ACTIVE", "", false)
      if a == "1" then
        reaper.GetSetEnvelopeInfo_String(env, "ACTIVE", "0", true)
        off[#off + 1] = env
      end
    end
  end
  fn()
  for _, env in ipairs(off) do reaper.GetSetEnvelopeInfo_String(env, "ACTIVE", "1", true) end
end

-- Reads a take in item time, mono sum, at sample rate sr.
local function read_take(take, sr)
  local nch = clamp(reaper.GetMediaSourceNumChannels(reaper.GetMediaItemTake_Source(take)), 1, 2)
  local acc = reaper.CreateTakeAudioAccessor(take)
  local len = reaper.GetMediaItemInfo_Value(reaper.GetMediaItemTake_Item(take), "D_LENGTH")
  local total, x, BLOCK = math.floor(len * sr), {}, 8192
  local buf = reaper.new_array(BLOCK * nch)
  local done = 0
  while done < total do
    local cnt = math.min(BLOCK, total - done)
    buf.clear()
    local got = reaper.GetAudioAccessorSamples(acc, sr, nch, done / sr, cnt, buf)
    local t = got > 0 and buf.table(1, cnt * nch)
    for i = 1, cnt do
      if not t then x[done + i] = 0
      elseif nch == 1 then x[done + i] = t[i]
      else x[done + i] = 0.5 * (t[2 * i - 1] + t[2 * i]) end
    end
    done = done + cnt
  end
  reaper.DestroyAudioAccessor(acc)
  return x, len
end

-- YIN on every frame. Returns frames[i] = { rms, f1, cost1, f2, cost2, ... }, frame i at (i-1)*HOP_S.
-- Yields regularly with the progress (0..1) when run inside a coroutine.
local function find_candidates(x, fmin, fmax)
  local n = #x
  local tmin, tmax = math.max(2, math.floor(SR / fmax)), math.ceil(SR / fmin) + 1
  local half = (WIN + tmax) // 2 + 1
  for i = 1 - half, 0 do x[i] = 0 end       -- silence around the item
  for i = n + 1, n + half + HOP do x[i] = 0 end
  local frames, dn = {}, { [0] = 1 }
  local count = n // HOP + 1
  local yieldable = coroutine.isyieldable()
  for fr = 1, count do
    local c = (fr - 1) * HOP
    local e, w0 = 0, c - WIN // 2
    for j = w0 + 1, w0 + WIN do e = e + x[j] * x[j] end
    local out = { math.sqrt(e / WIN) }
    if e > 1e-9 * WIN then
      -- Difference function (every lag centred on the same instant), cumulative mean normalized.
      local sum = 0
      for tau = 1, tmax do
        local s, d = c - (WIN + tau) // 2, 0
        for j = s + 1, s + WIN do
          local a = x[j] - x[j + tau]
          d = d + a * a
        end
        sum = sum + d
        dn[tau] = sum > 0 and d * tau / sum or 1
      end
      for tau = tmin, tmax - 1 do
        local y0, y1, y2 = dn[tau - 1], dn[tau], dn[tau + 1]
        if y1 < 0.8 and y1 <= y0 and y1 < y2 then
          local den = y0 - 2 * y1 + y2
          local o = den > 0 and 0.5 * (y0 - y2) / den or 0
          local cost = math.max(0, y1 - 0.25 * (y0 - y2) * o)
          local f = SR / (tau + o)
          if f >= fmin and f <= fmax then
            out[#out + 1] = f
            out[#out + 1] = cost
          end
        end
      end
    end
    frames[fr] = out
    if yieldable and fr % 8 == 0 then coroutine.yield(fr / count) end
  end
  return frames
end

-- Best path through the candidates (an octave jump costs more than a slightly worse match).
-- Only candidates between lo and hi (Hz) are used. ref = usual pitch of the voice (Hz): at equal
-- match the higher octave wins, and this does not change what counts as voiced around ref.
-- Returns st[i] = semitones or false (unvoiced).
local function track_path(frames, threshold, gate_db, ref, lo, hi)
  local peak = 0
  for _, f in ipairs(frames) do peak = math.max(peak, f[1]) end
  local gate = peak * 10 ^ (gate_db / 20)
  local SWITCH, JUMP, LOW, BASE = 0.16, 1.2, 0.08, 0.05
  local prev_cost, prev_f, back, states = { 0 }, { false }, {}, {}
  for i, fr in ipairs(frames) do
    local f, cost = { false }, { threshold }
    if fr[1] > gate then
      for k = 2, #fr, 2 do
        if fr[k] >= lo and fr[k] <= hi then
          f[#f + 1] = log2(fr[k])
          cost[#cost + 1] = fr[k + 1] + BASE + LOW * log2(ref / fr[k])
        end
      end
    else
      cost[1] = 0
    end
    local bk, new = {}, {}
    for a = 1, #f do
      local best, bi = math.huge, 1
      for b = 1, #prev_f do
        local tr
        if f[a] and prev_f[b] then tr = JUMP * math.abs(f[a] - prev_f[b])
        elseif f[a] or prev_f[b] then tr = SWITCH
        else tr = 0 end
        local c = prev_cost[b] + tr
        if c < best then best, bi = c, b end
      end
      new[a], bk[a] = best + cost[a], bi
    end
    states[i], back[i], prev_cost, prev_f = f, bk, new, f
  end
  local k, best = 1, math.huge
  for a, c in ipairs(prev_cost) do if c < best then best, k = c, a end end
  local st = {}
  for i = 1, #frames do st[i] = false end
  for i = #frames, 1, -1 do
    local v = states[i][k]
    st[i] = v and st_of(2 ^ v) or false
    k = back[i][k]
  end
  -- Drop voiced blips shorter than 40 ms: they are noise, not intonation.
  local i = 1
  while i <= #st do
    if st[i] then
      local j = i
      while st[j + 1] do j = j + 1 end
      if (j - i + 1) * HOP_S < 0.04 then for q = i, j do st[q] = false end end
      i = j + 1
    else i = i + 1 end
  end
  return st
end

-- Range and usual pitch of a voice, from a first pass: the bulk of its frames, with room for
-- expressive rises and falls but not for an octave error.
local function voice_range(st)
  local v = {}
  for _, x in ipairs(st) do if x then v[#v + 1] = x end end
  if #v < 20 then return opt.fmin, opt.fmax end
  table.sort(v)
  local q10, q90 = v[math.ceil(#v * 0.1)], v[math.ceil(#v * 0.9)]
  return math.max(opt.fmin, hz_of(q10 - 6)), math.min(opt.fmax, hz_of(q90 + 8)), hz_of(v[math.ceil(#v * 0.5)])
end

-- Gaussian smoothing (no delay), ms = standard deviation.
local function gauss(c, ms)
  local sigma, n = ms / 1000 / HOP_S, #c
  if sigma <= 0.05 then return c end
  local rad, w, out = math.ceil(3 * sigma), {}, {}
  for k = -rad, rad do w[k] = math.exp(-0.5 * (k / sigma) ^ 2) end
  for a = 1, n do
    local sum, ws = 0, 0
    for k = -rad, rad do
      local q = clamp(a + k, 1, n)
      sum, ws = sum + w[k] * c[q], ws + w[k]
    end
    out[a] = sum / ws
  end
  return out
end

-- Continuous contour: median of 3, cosine bridge over the gaps (false), held ends, smoothing.
-- Returns contour (nil if there are only gaps), mean of the valid frames, first and last valid index.
local function make_contour(st, smooth_ms)
  local n, c = #st, {}
  local first, last
  local sum, cnt = 0, 0
  for i = 1, n do
    if st[i] then
      local a, b, d = st[i - 1], st[i], st[i + 1]
      if a and d then b = math.max(math.min(a, b), math.min(math.max(a, b), d)) end
      c[i] = b
      first, last = first or i, i
      sum, cnt = sum + b, cnt + 1
    end
  end
  if not first then return nil end
  for i = 1, first - 1 do c[i] = c[first] end
  for i = last + 1, n do c[i] = c[last] end
  local i = first
  while i < last do
    if c[i + 1] then i = i + 1
    else
      local j = i + 1
      while not c[j] do j = j + 1 end
      for q = i + 1, j - 1 do
        local u = 0.5 - 0.5 * math.cos(math.pi * (q - i) / (j - i))
        c[q] = c[i] + (c[j] - c[i]) * u
      end
      i = j
    end
  end
  c = gauss(c, smooth_ms)
  return c, sum / cnt, first, last
end

local function sample_at(c, t) -- t in seconds from the item start
  local p = clamp(t / HOP_S + 1, 1, #c)
  local i = math.floor(p)
  if i >= #c then return c[#c] end
  return c[i] + (c[i + 1] - c[i]) * (p - i)
end

-- Ramer-Douglas-Peucker on {t, v} points (vertical distance): keeps only the useful ones.
local function simplify(pts, tol)
  local keep, stack = { [1] = true, [#pts] = true }, { { 1, #pts } }
  while #stack > 0 do
    local s = table.remove(stack)
    local a, b = s[1], s[2]
    local pa, pb, worst, wi = pts[a], pts[b], tol, nil
    for i = a + 1, b - 1 do
      local v = pa[2] + (pb[2] - pa[2]) * (pts[i][1] - pa[1]) / (pb[1] - pa[1])
      local d = math.abs(pts[i][2] - v)
      if d > worst then worst, wi = d, i end
    end
    if wi then
      keep[wi] = true
      stack[#stack + 1] = { a, wi }
      stack[#stack + 1] = { wi, b }
    end
  end
  local out = {}
  for i = 1, #pts do if keep[i] then out[#out + 1] = pts[i] end end
  return out
end

---------------------------------------------------------------------------
-- Spectrum and filter fitting
---------------------------------------------------------------------------
local FSR, FN = 32000, 2048       -- 64 ms window, 15.6 Hz bins, up to 16 kHz
local FBINS, BIN = FN // 2, FSR / FN
local LP_OPEN, HP_OPEN = log2(20000), log2(20)
-- Octave-wide bands every 1/3 octave: wide enough to hold a harmonic of any voice.
local BANDS = {}
for k = 0, 25 do
  local f = 45 * 2 ^ (k / 3)
  BANDS[k + 1] = { math.max(1, math.floor(f / 2 ^ 0.5 / BIN + 0.5)), math.min(FBINS - 1, math.floor(f * 2 ^ 0.5 / BIN + 0.5)) }
end
local BAND_HZ = {}
for k = 1, #BANDS do BAND_HZ[k] = 45 * 2 ^ ((k - 1) / 3) end
local RANGE = 45 -- dB below the strongest band: noise, ignored
-- Cutoffs tried, every 1/4 octave (log2 Hz); the first one is "open".
local LP_GRID, HP_GRID = { LP_OPEN }, { HP_OPEN }
for k = 0, 26 do LP_GRID[#LP_GRID + 1] = log2(14000) - k / 4 end
for k = 0, 26 do HP_GRID[#HP_GRID + 1] = log2(60) + k / 4 end

local function band_levels(cum, out) -- cumulative power -> dB per band
  for b, e in ipairs(BANDS) do out[b] = 10 * math.log(cum[e[2]] - cum[e[1] - 1] + 1e-14, 10) end
  return out
end

-- Returns { bands = levels of every frame (dB), avg = average power of every bin }. May yield.
local function spectrum(x, count)
  local win, buf, half = {}, reaper.new_array(FN), FN // 2
  for i = 1, FN do win[i] = (0.5 - 0.5 * math.cos(2 * math.pi * (i - 0.5) / FN)) * 2 / FN end
  local avg, bands, seg, cum = {}, {}, {}, { [0] = 0 }
  local frames = 0
  for b = 1, FBINS - 1 do avg[b] = 0 end
  local yieldable = coroutine.isyieldable()
  for fr = 1, count do
    if fr % 2 == 0 then bands[fr] = bands[fr - 1] goto continue end -- every 10 ms is enough
    do
    local o = math.floor((fr - 1) * HOP_S * FSR + 0.5) - half
    for i = 1, FN do seg[i] = (x[o + i] or 0) * win[i] end
    buf.copy(seg)
    buf.fft_real(FN, true)
    local t = buf.table(1, FN)
    local c = 0
    frames = frames + 1
    for b = 1, FBINS - 1 do
      local re, im = t[2 * b + 1], t[2 * b + 2]
      local pw = re * re + im * im
      avg[b] = avg[b] + pw
      c = c + pw
      cum[b] = c
    end
    bands[fr] = band_levels(cum, {})
    if yieldable and fr % 16 == 1 then coroutine.yield(fr / count) end
    end
    ::continue::
  end
  for b = 1, FBINS - 1 do avg[b] = avg[b] / frames end
  return { bands = bands, avg = avg }
end

-- Average spectrum of the target through every pair of filters (12 dB/oct): model[lp][hp][band]. May yield.
local function filter_model(tgt)
  local model, cum = {}, { [0] = 0 }
  for l, lc in ipairs(LP_GRID) do
    model[l] = {}
    local fl = l == 1 and 1e9 or 2 ^ lc
    for h, hc in ipairs(HP_GRID) do
      local fh = h == 1 and 1e-3 or 2 ^ hc
      local c = 0
      for b = 1, FBINS - 1 do
        local f = b * BIN
        c = c + tgt.avg[b] / ((1 + (f / fl) ^ 4) * (1 + (fh / f) ^ 4))
        cum[b] = c
      end
      local m = band_levels(cum, {})
      m.max = math.max(table.unpack(m))
      model[l][h] = m
    end
    if coroutine.isyieldable() then coroutine.yield(l / #LP_GRID) end
  end
  return model
end

-- For every reference frame: the LPF and HPF (log2 Hz) that bring the average spectrum of the target
-- closest to the frame, whatever the level. May yield.
local function fit_filters(ref, tgt)
  local model = filter_model(tgt)
  local nb = #BANDS
  local function err(frame, l, h)
    local m = model[l][h]
    local g, n = 0, 0
    for b = 1, nb do
      if m[b] > m.max - 20 then g, n = g + frame[b] - m[b], n + 1 end
    end
    g = g / n
    local floor, e = m.max - RANGE, 0
    for b = 1, nb do
      local d = math.max(frame[b] - g, floor) - math.max(m[b], floor)
      e = e + (d < 0 and -d or d)
    end
    -- Prefer open filters when it makes no real difference.
    return e / nb + 0.03 * (l + h) + (l > 1 and 0.1 or 0) + (h > 1 and 0.1 or 0)
  end
  local lp, hp = {}, {}
  for i, frame in ipairs(ref.bands) do
    if frame == ref.bands[i - 1] then lp[i], hp[i] = lp[i - 1], hp[i - 1] goto continue end
    do
    local l, h, best = 1, 1, err(frame, 1, 1)
    repeat -- one filter at a time until nothing improves
      local improved = false
      for k = 1, #LP_GRID do
        local e = err(frame, k, h)
        if e < best - 1e-9 then best, l, improved = e, k, true end
      end
      for k = 1, #HP_GRID do
        local e = err(frame, l, k)
        if e < best - 1e-9 then best, h, improved = e, k, true end
      end
    until not improved
    lp[i], hp[i] = LP_GRID[l], HP_GRID[h]
    if coroutine.isyieldable() and i % 8 == 1 then coroutine.yield(i / #ref.bands) end
    end
    ::continue::
  end
  return { lp = lp, hp = hp, avg = model[1][1] }
end

-- Same as fit_filters, but compares each frame of the target with the frame of the reference heard
-- at the same moment. index(i) = reference frame for target frame i. May yield.
local function fit_moments(ref, tgt, index)
  local nb, m, best_l, best_h = #BANDS, {}, {}, {}
  local model = filter_model(tgt)
  local dry = model[1][1]
  local function err(frame, floor_r, own, l, h)
    local wet, mx = model[l][h], -1e9
    for b = 1, nb do
      m[b] = own[b] + wet[b] - dry[b]
      if m[b] > mx then mx = m[b] end
    end
    local g, n = 0, 0
    for b = 1, nb do
      if m[b] > mx - 20 then g, n = g + math.max(frame[b], floor_r) - m[b], n + 1 end
    end
    g = g / n
    local floor, e = mx - RANGE, 0
    for b = 1, nb do
      local d = math.max(frame[b] - g, floor) - math.max(m[b], floor)
      e = e + (d < 0 and -d or d)
    end
    return e / nb + 0.03 * (l + h) + (l > 1 and 0.1 or 0) + (h > 1 and 0.1 or 0)
  end
  for i, own in ipairs(tgt.bands) do
    local frame = ref.bands[index(i)]
    if not frame then best_l[i], best_h[i] = false, false
    elseif i % 2 == 0 then best_l[i], best_h[i] = best_l[i - 1], best_h[i - 1]
    else
      local fl = math.max(table.unpack(frame)) - RANGE
      local l, h, best = 1, 1, err(frame, fl, own, 1, 1)
      repeat
        local improved = false
        for k = 1, #LP_GRID do
          local e = err(frame, fl, own, k, h)
          if e < best - 1e-9 then best, l, improved = e, k, true end
        end
        for k = 1, #HP_GRID do
          local e = err(frame, fl, own, l, k)
          if e < best - 1e-9 then best, h, improved = e, k, true end
        end
      until not improved
      best_l[i], best_h[i] = LP_GRID[l], HP_GRID[h]
      if coroutine.isyieldable() and i % 8 == 1 then coroutine.yield(i / #tgt.bands) end
    end
  end
  return { lp = best_l, hp = best_h, moment = true }
end

---------------------------------------------------------------------------
-- Analysis objects
---------------------------------------------------------------------------
local function item_name(item)
  local take = reaper.GetActiveTake(item)
  local name = take and reaper.GetTakeName(take) or ""
  return name ~= "" and name or "(unnamed)"
end

local function new_voice(item)
  return { item = item, take = reaper.GetActiveTake(item), name = item_name(item) }
end

-- Changes when the item must be read again. The reference is heard with its envelopes.
local function item_key(v)
  local I, T = reaper.GetMediaItemInfo_Value, reaper.GetMediaItemTakeInfo_Value
  local key = { I(v.item, "D_LENGTH"), T(v.take, "D_STARTOFFS"), T(v.take, "D_PLAYRATE"),
    T(v.take, "D_PITCH"), T(v.take, "I_CHANMODE"), opt.fmin, opt.fmax }
  if v.is_ref then
    for _, name in ipairs({ "Pitch", "Volume" }) do
      local env = reaper.GetTakeEnvelopeByName(v.take, name)
      if env then key[#key + 1] = select(2, reaper.GetEnvelopeStateChunk(env, "", false)) end
    end
  end
  return table.concat(key, "|")
end

local function need_spectrum() return opt.do_lpf or opt.do_hpf or opt.do_eq end

local function is_stale(v)
  return v.key ~= item_key(v) or need_spectrum() and not v.spec
end

-- Must run on the main Lua thread: GetAudioAccessorSamples returns nil inside a coroutine.
local function read_audio(v)
  local function read()
    v.read_key = item_key(v)
    v.x, v.read_len = read_take(v.take, SR)
    v.x2 = need_spectrum() and read_take(v.take, FSR) or nil
  end
  if v.is_ref then read() else without_envelopes(v.take, read) end
end

-- The slow part; may yield.
local function analyse(v)
  if not v.x then read_audio(v) end
  local x, x2 = v.x, v.x2
  v.x, v.x2 = nil, nil
  local frames = find_candidates(x, opt.fmin, opt.fmax)
  local spec = x2 and spectrum(x2, #frames) or nil
  v.key, v.len, v.frames, v.spec, v.ckey = v.read_key, v.read_len, frames, spec, nil
end

-- The fast part, redone when a setting changes.
local function refresh(v)
  local ck = table.concat({ opt.threshold, opt.gate_db, opt.smooth_ms, opt.vol_smooth,
    tostring(opt.auto_range), tostring(v.frames) }, "|")
  if v.ckey == ck then return end
  v.ckey = ck
  v.lo, v.hi = opt.fmin, opt.fmax
  local ref = math.sqrt(v.lo * v.hi)
  v.st = track_path(v.frames, opt.threshold, opt.gate_db, ref, v.lo, v.hi)
  if opt.auto_range then
    v.lo, v.hi, ref = voice_range(v.st)
    if ref then v.st = track_path(v.frames, opt.threshold, opt.gate_db, ref, v.lo, v.hi) end
  end
  v.contour, v.mean, v.first, v.last = make_contour(v.st, opt.smooth_ms)
  -- Level in dB around the average of the sounding parts, silences held at the gate.
  local peak, sum, n = 0, 0, 0
  for _, f in ipairs(v.frames) do peak = math.max(peak, f[1]) end
  local gate = db(peak) + opt.gate_db
  v.level, v.sounding = {}, {}
  for i, f in ipairs(v.frames) do
    local d = db(f[1])
    v.sounding[i] = peak > 0 and d > gate
    if v.sounding[i] then sum, n = sum + d, n + 1 end
    v.level[i] = math.max(d, gate)
  end
  v.level_avg = n > 0 and sum / n or nil
  for i = 1, #v.level do v.level[i] = v.level[i] - (v.level_avg or 0) end
  v.level = gauss(v.level, opt.vol_smooth)
  -- Same, bridged over the silences: used to cancel the target's own dynamics.
  local own = {}
  for i = 1, #v.level do own[i] = v.sounding[i] and v.level[i] end
  v.own_level = make_contour(own, 0)
end

local function valid(v)
  return reaper.ValidatePtr2(0, v.item, "MediaItem*")
    and reaper.ValidatePtr2(0, v.take, "MediaItem_Take*") and reaper.GetActiveTake(v.item) == v.take
end

-- Time in the reference item heard together with time t of the target item.
local function aligned_time(src, tgt, t)
  if opt.align == 1 then
    return t + reaper.GetMediaItemInfo_Value(tgt.item, "D_POSITION")
             - reaper.GetMediaItemInfo_Value(src.item, "D_POSITION")
  elseif opt.align == 3 and tgt.contour then
    local s0, s1 = (src.first - 1) * HOP_S, (src.last - 1) * HOP_S
    local t0, t1 = (tgt.first - 1) * HOP_S, (tgt.last - 1) * HOP_S
    if t1 > t0 then return s0 + (t - t0) * (s1 - s0) / (t1 - t0) end
  end
  return t
end

-- Same, for a curve written at time t of the target item: includes the curve timing.
local function source_time(src, tgt, t) return aligned_time(src, tgt, t - opt.nudge_ms / 1000) end

-- What a filter fit depends on. Both voices must be refreshed.
local function fit_key(src, tgt)
  local key = tostring(src.spec) .. tostring(tgt.spec) .. tostring(opt.tone_match)
  if not opt.tone_match then return key end
  return ("%s %.4f %.4f"):format(key, aligned_time(src, tgt, 0), aligned_time(src, tgt, 1))
end

-- Filter fit of one target, kept until something it depends on changes. May yield.
local function fit_target(src, tgt)
  if not need_spectrum() then return end
  refresh(src)
  refresh(tgt)
  local key = fit_key(src, tgt)
  if tgt.fit and tgt.fit.key == key then return end
  local fit
  if opt.tone_match then
    local t0, t1 = aligned_time(src, tgt, 0), aligned_time(src, tgt, 1)
    fit = fit_moments(src.spec, tgt.spec, function(i)
      return math.floor((t0 + (t1 - t0) * (i - 1) * HOP_S) / HOP_S + 1.5)
    end)
  else fit = fit_filters(src.spec, tgt.spec) end
  fit.key = key
  tgt.fit = fit
end

-- Nil if the pair can be used with the current alignment, else an error.
local function pair_error(src, tgt)
  if opt.align == 3 and not (src.contour and tgt.contour) then
    return "No pitch found in " .. (src.contour and tgt or src).name .. " (needed to fit speech start/end)."
  end
  if opt.align == 1 and (source_time(src, tgt, tgt.len) <= 0 or source_time(src, tgt, 0) >= src.len) then
    return tgt.name .. " does not overlap the reference in time: use another alignment."
  end
end

-- Builds { {item time, value}, ... } over the target; fn(source time, target time) -> value.
local function build_curve(src, tgt, fn)
  local err = pair_error(src, tgt)
  if err then return nil, err end
  local pts, n = {}, math.max(2, math.ceil(tgt.len / HOP_S) + 1)
  for i = 1, n do
    local t = i == n and tgt.len or (i - 1) * HOP_S
    pts[i] = { t, fn(source_time(src, tgt, t), t) }
  end
  return pts
end

-- Semitone shift; or nil, error.
local function shift_curve(src, tgt)
  if not src.contour then return nil, "No pitch found in the reference item." end
  if opt.absolute and not tgt.contour then
    return nil, "No pitch found in " .. tgt.name .. " (needed for absolute pitch)."
  end
  local avg = opt.avg_hz > 0 and st_of(opt.avg_hz) or src.mean
  return build_curve(src, tgt, function(ts, t)
    local dev = (sample_at(src.contour, ts) - avg) * opt.scale_pct / 100
    local v = clamp(dev, -opt.max_dev, opt.max_dev) + opt.base_st
    return opt.absolute and v + avg - sample_at(tgt.contour, t) or v
  end)
end

-- Gain in dB; or nil, error. Nothing is changed where there is no reference.
local function volume_curve(src, tgt)
  if not src.level_avg then return nil, "The reference item is silent." end
  return build_curve(src, tgt, function(ts, t)
    if ts < 0 or ts > src.len then return 0 end
    local v = sample_at(src.level, ts) * opt.vol_pct / 100
    if opt.vol_match and tgt.own_level then v = v - sample_at(tgt.own_level, t) end
    return clamp(v, -opt.vol_cut, opt.vol_boost)
  end)
end

-- Cutoff in log2 Hz, which = "lp" or "hp"; or nil, error.
local function filter_curve(src, tgt, which)
  local fit = tgt.fit
  if not fit then return nil, "The filters are not analysed yet." end
  local ck = table.concat({ opt.filt_smooth, opt.lp_min, opt.hp_max, src.ckey, tgt.ckey }, "|")
  if fit.ckey ~= ck then
    fit.ckey = ck
    for _, k in ipairs({ "lp", "hp" }) do
      local c = {}
      for i, v in ipairs(fit[k]) do
        if fit.moment then
          local q = math.floor(aligned_time(src, tgt, (i - 1) * HOP_S) / HOP_S + 1.5)
          c[i] = tgt.sounding[i] and src.sounding[q] and v or false
        else c[i] = src.sounding[i] and v end
        -- Limited before the smoothing: a stray value must not pull its neighbours.
        if c[i] then c[i] = k == "lp" and math.max(c[i], log2(opt.lp_min)) or k == "hp" and math.min(c[i], log2(opt.hp_max)) end
      end
      fit[k .. "_c"] = make_contour(c, opt.filt_smooth)
    end
  end
  local c, open = fit[which .. "_c"], which == "lp" and LP_OPEN or HP_OPEN
  if not c then return nil, "The reference and the target are never heard together." end
  return build_curve(src, tgt, function(ts, t)
    if ts < 0 or ts > src.len then return open end
    if fit.moment then ts = t - opt.nudge_ms / 1000 end -- that contour runs on the target's time
    local v = open + (sample_at(c, ts) - open) * opt.filt_pct / 100
    if which == "lp" then return clamp(v, log2(opt.lp_min), open) end
    return clamp(v, open, log2(opt.hp_max))
  end)
end

-- Response of a bell in octave-wide bands, per dB of gain. Pro-Q 4 shows sqrt(2) times the Q of the
-- usual peaking filter.
local EQ_Q = 0.7
local function bell_shape(hz)
  local out, A, q = {}, 10 ^ (6 / 40), EQ_Q / 2 ^ 0.5
  for b, f in ipairs(BAND_HZ) do
    local sum = 0
    for k = -2, 2 do
      local w = f * 2 ^ (k / 5) / hz
      local a = (1 - w * w) ^ 2
      sum = sum + 10 * math.log((a + (w * A / q) ^ 2) / (a + (w / (A * q)) ^ 2), 10)
    end
    out[b] = sum / 5 / 6
  end
  return out
end

-- Solves the symmetric system m x = v (modified in place).
local function solve(m, v)
  local n = #v
  for i = 1, n do
    for j = i + 1, n do
      local k = m[j][i] / m[i][i]
      for c = i, n do m[j][c] = m[j][c] - k * m[i][c] end
      v[j] = v[j] - k * v[i]
    end
  end
  for i = n, 1, -1 do
    for c = i + 1, n do v[i] = v[i] - m[i][c] * v[c] end
    v[i] = v[i] / m[i][i]
  end
  return v
end

-- Gains in dB of the three fixed bands: { points, points, points }; or nil, error.
-- At each moment, least squares on the difference between the spectra of the reference and of the
-- target heard through its LPF and HPF, whatever the level.
local function eq_curves(src, tgt)
  if not (tgt.fit and src.spec and tgt.spec) then return nil, "The spectrum is not analysed yet." end
  local err = pair_error(src, tgt)
  if err then return nil, err end
  local key = { src.ckey, tgt.ckey, tgt.fit.key, aligned_time(src, tgt, 0), aligned_time(src, tgt, 1) }
  for _, k in ipairs({ "eq_pct", "eq_smooth", "eq_f1", "eq_f2", "eq_f3", "eq_r1", "eq_r2", "eq_r3", "nudge_ms",
    "do_lpf", "do_hpf", "filt_pct", "filt_smooth", "lp_min", "hp_max" }) do key[#key + 1] = tostring(opt[k]) end
  key = table.concat(key, "|")
  if tgt.eq and tgt.eq.key == key then return tgt.eq end
  local nudge = opt.nudge_ms / 1000
  local function values(pts)
    local v = {}
    for i, p in ipairs(pts or {}) do v[i] = p[2] end
    return pts and v
  end
  local lp = values(opt.do_lpf and filter_curve(src, tgt, "lp"))
  local hp = values(opt.do_hpf and filter_curve(src, tgt, "hp"))
  local nb, basis = #BANDS, {}
  do
    local s1, s2, s3 = bell_shape(opt.eq_f1), bell_shape(opt.eq_f2), bell_shape(opt.eq_f3)
    for b = 1, nb do basis[b] = { s1[b], s2[b], s3[b], 1 } end -- 1 = level, not transferred
  end
  local gains, h = { {}, {}, {} }, {}
  local function fit_frame(ref, own, t)
    local fl, fh = lp and 2 ^ sample_at(lp, t + nudge), hp and 2 ^ sample_at(hp, t + nudge)
    local hmax, rmax = -1e9, math.max(table.unpack(ref))
    for b = 1, nb do
      h[b] = own[b]
      if fl then h[b] = h[b] - 10 * math.log(1 + (BAND_HZ[b] / fl) ^ 4, 10) end
      if fh then h[b] = h[b] - 10 * math.log(1 + (fh / BAND_HZ[b]) ^ 4, 10) end
      hmax = math.max(hmax, h[b])
    end
    local m, v = {}, { 0, 0, 0, 0 }
    for a = 1, 4 do m[a] = { 0, 0, 0, 0 } end
    for b = 1, nb do
      -- Bands that are weak in both sounds count less, bands that are noise in both do not count.
      local x, y = ref[b] - rmax + RANGE, h[b] - hmax + RANGE
      local w = clamp(math.max(x, y) / (RANGE / 2), 0, 1)
      local d, B = math.max(x, 0) - math.max(y, 0), basis[b]
      for a = 1, 4 do
        v[a] = v[a] + w * B[a] * d
        for c = 1, 4 do m[a][c] = m[a][c] + w * B[a] * B[c] end
      end
    end
    for a = 1, 3 do m[a][a] = m[a][a] + 0.3 end -- no large gains that cancel each other
    return solve(m, v)
  end
  local last = false
  for i = 1, #tgt.spec.bands do
    if i % 2 == 1 then -- the spectrum changes every 10 ms
      local t = (i - 1) * HOP_S
      local q = math.floor(aligned_time(src, tgt, t) / HOP_S + 1.5)
      local ref, own = src.spec.bands[q], tgt.fit.avg or tgt.spec.bands[i]
      last = ref and src.sounding[q] and (tgt.fit.avg or tgt.sounding[i]) and fit_frame(ref, own, t) or false
    end
    for k = 1, 3 do gains[k][i] = last and last[k] end
  end
  local eq = { key = key }
  for k = 1, 3 do
    local c, lim = make_contour(gains[k], opt.eq_smooth), opt["eq_r" .. k]
    eq[k] = build_curve(src, tgt, function(ts, t)
      if not c or ts < 0 or ts > src.len then return 0 end
      return clamp(sample_at(c, t - nudge) * opt.eq_pct / 100, -lim, lim)
    end)
  end
  tgt.eq = eq
  return eq
end

---------------------------------------------------------------------------
-- Plugin parameters: semitones <-> normalized value
---------------------------------------------------------------------------
local UNITS = { "Auto", "Semitones", "Cents", "Octaves", "Ratio", "Manual range" }

local function parse_number(s)
  s = s:gsub("\226\136\146", "-") -- Unicode minus
  return tonumber(s:match("[-+]?%d+%.?%d*"))
end

-- Reads the law of a parameter from the values the plugin displays.
-- Returns a list of {normalized, semitones}, unit name, stepped?; or nil, reason.
local function calibrate(track, fx, param)
  if opt.unit == 6 then
    if opt.man_hi <= opt.man_lo then return nil, "The manual range is empty or reversed." end
    return { { 0, opt.man_lo }, { 1, opt.man_hi } }, "manual", false
  end
  local _, pname = reaper.TrackFX_GetParamName(track, fx, param)
  local raw, text, N = {}, pname, 200
  for i = 0, N do
    local ok, s = reaper.TrackFX_FormatParamValueNormalized(track, fx, param, i / N, "")
    local v = ok and s and parse_number(s)
    if not v then raw = nil break end
    raw[i] = v
    if i == 0 then text = text .. " " .. s end
  end
  if not raw then -- e.g. JSFX: use the native slider range
    local _, mn, mx = reaper.TrackFX_GetParamEx(track, fx, param)
    if mn < 0 and mx > 0 and mx <= 48 then return { { 0, mn }, { 1, mx } }, "Semitones", false end
    return nil, "This parameter does not display a number: choose another one, or 'Manual range'."
  end
  local unit = UNITS[opt.unit]
  if unit == "Auto" then
    local low = text:lower()
    if low:find("cent") then unit = "Cents"
    elseif low:find("oct") then unit = "Octaves"
    elseif raw[0] > 0 and raw[0] < 1 and raw[N] > 1 and raw[N] <= 16 then unit = "Ratio"
    else unit = "Semitones" end
  end
  local map, distinct = {}, 1
  for i = 0, N do
    local v = raw[i]
    if unit == "Cents" then v = v / 100
    elseif unit == "Octaves" then v = v * 12
    elseif unit == "Ratio" then
      if v <= 0 then return nil, "The parameter reaches a ratio of 0: choose 'Manual range'." end
      v = 12 * log2(v)
    end
    map[i + 1] = { i / N, v }
    if i > 0 then
      if v < map[i][2] - 1e-9 then return nil, "This parameter is not a pitch shift (values go down)." end
      if v > map[i][2] + 1e-9 then distinct = distinct + 1 end
    end
  end
  local lo, hi = map[1][2], map[N + 1][2]
  if hi - lo < 0.5 or lo > 0 or hi < 0 then return nil, "This parameter does not look like a pitch shift." end
  -- The display is rounded: when the law is linear, use the exact line.
  local step, dev = (hi - lo) / (distinct - 1), 0
  for _, m in ipairs(map) do dev = math.max(dev, math.abs(m[2] - (lo + (hi - lo) * m[1]))) end
  if dev <= step * 1.01 + 0.02 then map = { { 0, lo }, { 1, hi } } end
  return map, unit, distinct < 60 and step >= 0.5
end

local function to_norm(map, st)
  if st <= map[1][2] then return map[1][1] end
  for i = 2, #map do
    local p, q = map[i - 1], map[i]
    if st <= q[2] and q[2] > p[2] then return p[1] + (q[1] - p[1]) * (st - p[2]) / (q[2] - p[2]) end
  end
  return map[#map][1]
end

-- Most likely pitch parameter of a plugin, or nil.
local function guess_param(track, fx)
  local best, bi = 0, nil
  for p = 0, math.min(reaper.TrackFX_GetNumParams(track, fx), 400) - 1 do
    local _, name = reaper.TrackFX_GetParamName(track, fx, p)
    local l, s = name:lower(), 0
    if l:find("shift %(full range%)") then s = 6
    elseif l == "pitch" or l == "pitch shift" then s = 5
    elseif l:find("formant") or l:find("mode") or l:find("min") or l:find("max") then s = 0
    elseif l:find("pitch") or l:find("transpose") or l:find("semitone") then s = 3
    elseif l:find("shift") then s = 2 end
    if s > best then best, bi = s, p end
  end
  return bi
end

---------------------------------------------------------------------------
-- Writing envelopes
---------------------------------------------------------------------------
local function take_envelope(tgt, name, command)
  local env = reaper.GetTakeEnvelopeByName(tgt.take, name)
  if not env then
    -- The action works on the selection: select only this item, then restore.
    local sel = {}
    for i = 0, reaper.CountSelectedMediaItems(0) - 1 do sel[#sel + 1] = reaper.GetSelectedMediaItem(0, i) end
    reaper.SelectAllMediaItems(0, false)
    reaper.SetMediaItemSelected(tgt.item, true)
    reaper.Main_OnCommand(command, 0)
    reaper.SelectAllMediaItems(0, false)
    for _, it in ipairs(sel) do reaper.SetMediaItemSelected(it, true) end
    env = reaper.GetTakeEnvelopeByName(tgt.take, name)
  end
  if env then
    reaper.GetSetEnvelopeInfo_String(env, "ACTIVE", "1", true)
    reaper.GetSetEnvelopeInfo_String(env, "VISIBLE", "1", true)
  end
  return env
end

-- Range of take pitch envelopes set in the preferences (low byte of pitchenvrange).
local function take_env_range()
  local _, v = reaper.get_config_var_string("pitchenvrange")
  local r = (math.tointeger(tonumber(v) or 0) or 0) & 0xff
  return r > 0 and r or 3
end

-- Highest "Soloist" mode available, monophonic submode.
local function soloist_mode()
  local found
  for m = 0, 63 do
    local ok, name = reaper.EnumPitchShiftModes(m)
    if not ok then break end
    if name and name:find("Soloist") then found = m end
  end
  return found and found << 16
end

local function clip_points(pts, lo, hi)
  local clipped, out = 0, {}
  for i, p in ipairs(pts) do
    if p[2] < lo - 1e-6 or p[2] > hi + 1e-6 then clipped = clipped + 1 end
    out[i] = { p[1], clamp(p[2], lo, hi) }
  end
  return out, clipped
end

local VOL_TOL, FILT_TOL, EQ_TOL = 0.4, 0.06, 0.3 -- envelope simplification: dB, octaves, dB

-- The writers return number of points, number of clipped frames; or nil, error.
local function replace_take_points(tgt, env, pts, value)
  local rate = reaper.GetMediaItemTakeInfo_Value(tgt.take, "D_PLAYRATE")
  reaper.DeleteEnvelopePointRange(env, -1e6, 1e6)
  for _, p in ipairs(pts) do -- take envelope time runs at the take play rate
    reaper.InsertEnvelopePoint(env, p[1] * rate, value(p[2]), 0, 0, false, true)
  end
  reaper.Envelope_SortPoints(env)
end

local function write_take_pitch(tgt, pts)
  local env = take_envelope(tgt, "Pitch", 41612) -- Take: Toggle take pitch envelope
  if not env then return nil, "Could not create the take pitch envelope of " .. tgt.name end
  if opt.soloist then
    local m = soloist_mode()
    if m then reaper.SetMediaItemTakeInfo_Value(tgt.take, "I_PITCHMODE", m) end
  end
  local range = take_env_range()
  local clean, clipped = clip_points(pts, -range, range)
  clean = simplify(clean, opt.tolerance)
  replace_take_points(tgt, env, clean, function(v) return v end)
  return #clean, clipped
end

local function write_take_volume(tgt, pts)
  local env = take_envelope(tgt, "Volume", 40693) -- Take: Toggle take volume envelope
  if not env then return nil, "Could not create the take volume envelope of " .. tgt.name end
  local mode = reaper.GetEnvelopeScalingMode(env)
  local clean = simplify(pts, VOL_TOL)
  replace_take_points(tgt, env, clean, function(v) return reaper.ScaleToEnvelopeMode(mode, 10 ^ (v / 20)) end)
  return #clean, 0
end

-- The Pro-Q 4 that receives the filter curves: band 1 is the HPF, band 2 the LPF, bands 3 to 5 the
-- dynamic EQ.
local EQ_NAME, EQ_PLUGIN = "Contour Filters", "Pro-Q 4 (FabFilter)"
local BAND = { hp = 0, lp = 23, 46, 69, 92 } -- first parameter of the band
local USED, FREQ, GAIN, Q, SHAPE, SLOPE = 0, 2, 3, 4, 5, 6
local EQ_LAG = 0.017 -- Pro-Q 4 glides to each new value over about 35 ms: write the curves earlier
local SHAPE_OF = { hp = "Low Cut", lp = "High Cut" }

-- Law of a parameter: { {normalized, value}, ... }, value = log2 Hz, or as displayed if `plain`.
local function eq_map(track, fx, param, plain)
  local map = {}
  for i = 0, 400 do
    local ok, txt = reaper.TrackFX_FormatParamValueNormalized(track, fx, param, i / 400, "")
    local v = ok and parse_number(txt)
    if not v or not plain and v <= 0 then return nil, "The EQ does not display its values." end
    map[#map + 1] = { i / 400, plain and v or log2(v) }
  end
  return map
end

-- A filter that is fully open goes to the end of the EQ's range, where it is inaudible.
local function open_fully(v, which, map)
  if which == "lp" and v >= LP_OPEN - 0.01 then return map[#map][2] end
  if which == "hp" and v <= HP_OPEN + 0.01 then return map[1][2] end
  return v
end

-- Sets a parameter to the choice displayed as `text`.
local function set_choice(track, fx, param, text)
  for i = 0, 200 do
    local ok, txt = reaper.TrackFX_FormatParamValueNormalized(track, fx, param, i / 200, "")
    if ok and txt == text then
      reaper.TrackFX_SetParamNormalized(track, fx, param, i / 200)
      return true
    end
  end
  return false
end

-- Turns a band into a fully open 12 dB/oct cut.
local function setup_band(track, fx, which)
  local b = BAND[which]
  local _, name = reaper.TrackFX_GetParamName(track, fx, b + FREQ)
  if not name:find("Frequency") then return false end
  local ok = set_choice(track, fx, b + SHAPE, SHAPE_OF[which]) and set_choice(track, fx, b + SLOPE, "12 dB/oct")
  reaper.TrackFX_SetParamNormalized(track, fx, b + FREQ, which == "lp" and 1 or 0)
  return ok
end

-- Turns a band into a bell at a fixed frequency.
local function setup_bell(track, fx, k, freq_map)
  local b = BAND[k]
  local q_map = eq_map(track, fx, b + Q, true)
  if not q_map or not set_choice(track, fx, b + SHAPE, "Bell") then return false end
  reaper.TrackFX_SetParamNormalized(track, fx, b + FREQ, to_norm(freq_map, log2(opt["eq_f" .. k])))
  reaper.TrackFX_SetParamNormalized(track, fx, b + Q, to_norm(q_map, EQ_Q))
  return true
end

-- The same curve, `s` seconds earlier.
local function advance(pts, s)
  local v, out = {}, {}
  for i, p in ipairs(pts) do v[i] = p[2] end
  for i, p in ipairs(pts) do out[i] = { p[1], sample_at(v, p[1] + s) } end
  return out
end

-- Versions 1.2 and 1.3 wrote to a ReaEQ: copies its curves to the Pro-Q 4 and takes its place.
local function convert_reaeq(track, old, fx)
  local map = eq_map(track, fx, BAND.lp + FREQ)
  for which, param in pairs({ hp = 0, lp = 3 }) do
    local from, law = reaper.GetFXEnvelope(track, old, param, false), eq_map(track, old, param)
    if not (map and law) then return false end
    if from and reaper.CountEnvelopePoints(from) > 0 then
      local to = reaper.GetFXEnvelope(track, fx, BAND[which] + FREQ, true)
      if not to then return false end
      reaper.DeleteEnvelopePointRange(to, -1e6, 1e6)
      for i = 0, reaper.CountEnvelopePoints(from) - 1 do
        local _, t, v, shape, tension = reaper.GetEnvelopePoint(from, i)
        local k = clamp(v, 0, 1) * (#law - 1)
        local a = math.min(math.floor(k), #law - 2)
        local hz = law[a + 1][2] + (law[a + 2][2] - law[a + 1][2]) * (k - a)
        reaper.InsertEnvelopePoint(to, t, to_norm(map, open_fully(hz, which, map)), shape, tension, false, true)
      end
      reaper.Envelope_SortPoints(to)
      for _, key in ipairs({ "ACTIVE", "VISIBLE" }) do
        local _, v = reaper.GetSetEnvelopeInfo_String(from, key, "", false)
        reaper.GetSetEnvelopeInfo_String(to, key, v, true)
      end
      reaper.TrackFX_SetParamNormalized(track, fx, BAND[which] + USED, 1)
    end
  end
  reaper.TrackFX_Delete(track, old)
  if fx - 1 ~= old then reaper.TrackFX_CopyToTrack(track, fx - 1, track, old, true) end
  return true
end

-- Returns the index of the filter EQ of a track, added if needed; or nil, error.
local function filter_eq(track)
  local old
  for i = 0, reaper.TrackFX_GetCount(track) - 1 do
    local _, n = reaper.TrackFX_GetNamedConfigParm(track, i, "renamed_name")
    if n == EQ_NAME then
      local _, plugin = reaper.TrackFX_GetNamedConfigParm(track, i, "original_name")
      if plugin:find(EQ_PLUGIN, 1, true) then return i end
      if plugin:find("ReaEQ", 1, true) then old = old or i end
    end
  end
  local fx = reaper.TrackFX_AddByName(track, EQ_PLUGIN, false, -1)
  if fx < 0 then return nil, "FabFilter Pro-Q 4 was not found: install it, or untick Low-pass, High-pass and 3-band EQ." end
  reaper.TrackFX_SetNamedConfigParm(track, fx, "renamed_name", EQ_NAME)
  if not (setup_band(track, fx, "hp") and setup_band(track, fx, "lp")) then
    reaper.TrackFX_Delete(track, fx)
    return nil, "Pro-Q 4 could not be set up (unexpected version)."
  end
  if old then
    if not convert_reaeq(track, old, fx) then
      reaper.TrackFX_Delete(track, fx)
      return nil, "The curves of the previous ReaEQ could not be converted."
    end
    return old
  end
  return fx
end

local function write_fx_envelope(tgt, pts, fx, param, map, tol)
  local track = reaper.GetMediaItemTrack(tgt.item)
  local env = reaper.GetFXEnvelope(track, fx, param, true)
  if not env then return nil, "Could not create the parameter envelope." end
  reaper.GetSetEnvelopeInfo_String(env, "ACTIVE", "1", true)
  reaper.GetSetEnvelopeInfo_String(env, "VISIBLE", "1", true)
  local _, mn, mx = reaper.TrackFX_GetParamEx(track, fx, param)
  local clean, clipped = clip_points(pts, map[1][2], map[#map][2])
  clean = simplify(clean, tol)
  local pos = reaper.GetMediaItemInfo_Value(tgt.item, "D_POSITION")
  local t0, t1, E = pos, pos + tgt.len, 0.001
  -- Keep the automation outside the item as it was.
  local _, before = reaper.Envelope_Evaluate(env, math.max(0, t0 - E), 0, 0)
  local _, after = reaper.Envelope_Evaluate(env, t1 + E, 0, 0)
  reaper.DeleteEnvelopePointRange(env, t0 - E * 1.5, t1 + E * 1.5)
  if t0 >= E then reaper.InsertEnvelopePoint(env, t0 - E, before, 0, 0, false, true) end
  for _, p in ipairs(clean) do
    reaper.InsertEnvelopePoint(env, pos + p[1], mn + (mx - mn) * to_norm(map, p[2]), 0, 0, false, true)
  end
  reaper.InsertEnvelopePoint(env, t1 + E, after, 0, 0, false, true)
  reaper.Envelope_SortPoints(env)
  return #clean, clipped
end

-- fxsel = { fx = index, param = index } for plugin output. Returns ok, message.
local function apply(src, tgts, fxsel)
  if not (opt.do_pitch or opt.do_volume or opt.do_lpf or opt.do_hpf or opt.do_eq) then
    return false, "Tick at least one curve to transfer."
  end
  local jobs = {}
  for _, tgt in ipairs(tgts) do -- check everything before touching the project
    local j, err = { tgt = tgt }, nil
    local track = reaper.GetMediaItemTrack(tgt.item)
    if opt.do_pitch then
      j.pitch, err = shift_curve(src, tgt)
      if err then return false, err end
      if opt.output == 2 then
        if not fxsel.fx or not fxsel.param or fxsel.fx >= reaper.TrackFX_GetCount(track)
          or fxsel.track and fxsel.track ~= track then
          return false, "Pitch tab: choose a plugin and a parameter on the target track (all targets on one track)."
        end
        j.map, err = calibrate(track, fxsel.fx, fxsel.param)
        if not j.map then return false, err end
      end
    end
    if opt.do_volume then
      j.volume, err = volume_curve(src, tgt)
      if err then return false, err end
    end
    for _, k in ipairs({ "lp", "hp" }) do
      if opt["do_" .. k .. "f"] then
        j[k], err = filter_curve(src, tgt, k)
        if err then return false, err end
      end
    end
    if opt.do_eq then
      j.eq, err = eq_curves(src, tgt)
      if err then return false, err end
    end
    jobs[#jobs + 1] = j
  end

  local counts, clipped, err = { 0, 0, 0, 0, 0 }, 0, nil
  local function done(k, n, c)
    if not n then err = err or c return end
    counts[k], clipped = counts[k] + n, clipped + c
  end
  reaper.Undo_BeginBlock()
  reaper.PreventUIRefresh(1)
  for _, j in ipairs(jobs) do
    if j.lp or j.hp or j.eq then -- first: the only step that depends on an installed plugin
      local track = reaper.GetMediaItemTrack(j.tgt.item)
      local fx, e = filter_eq(track)
      local map
      if fx then map, e = eq_map(track, fx, BAND.lp + FREQ) end
      if not map then err = e break end
      for k, which in ipairs({ "lp", "hp" }) do
        if j[which] then
          for _, p in ipairs(j[which]) do p[2] = open_fully(p[2], which, map) end
          done(2 + k, write_fx_envelope(j.tgt, advance(j[which], EQ_LAG), fx, BAND[which] + FREQ, map, FILT_TOL))
          reaper.TrackFX_SetParamNormalized(track, fx, BAND[which] + USED, 1)
        end
      end
      for k = 1, j.eq and 3 or 0 do
        local gain_map = eq_map(track, fx, BAND[k] + GAIN, true)
        if not gain_map or not setup_bell(track, fx, k, map) then
          err = "Pro-Q 4 could not be set up (unexpected version)."
          break
        end
        done(5, write_fx_envelope(j.tgt, advance(j.eq[k], EQ_LAG), fx, BAND[k] + GAIN, gain_map, EQ_TOL))
        reaper.TrackFX_SetParamNormalized(track, fx, BAND[k] + USED, 1)
      end
    end
    if j.pitch and opt.output == 2 then
      done(1, write_fx_envelope(j.tgt, j.pitch, fxsel.fx, fxsel.param, j.map, opt.tolerance))
    elseif j.pitch then done(1, write_take_pitch(j.tgt, j.pitch)) end
    if j.volume then done(2, write_take_volume(j.tgt, j.volume)) end
    if err then break end
  end
  reaper.PreventUIRefresh(-1)
  reaper.TrackList_AdjustWindows(false)
  reaper.UpdateArrange()
  reaper.Undo_EndBlock("Pitch Contour Transfer: write curves", -1)
  if err then return false, err end
  local parts = {}
  for k, name in ipairs({ "pitch", "volume", "LPF", "HPF", "EQ" }) do
    if counts[k] > 0 then parts[#parts + 1] = name .. " " .. counts[k] end
  end
  local msg = ("Points written on %d item(s): %s."):format(#jobs, table.concat(parts, ", "))
  if clipped > 0 then
    msg = msg .. (" Warning: %.2f s of pitch went past the range of the %s and was clipped."):format(clipped * HOP_S,
      opt.output == 1 and ("take pitch envelope (+/-%d st, set in Preferences)"):format(take_env_range())
      or "plugin parameter")
  end
  return true, msg
end

-- Test hook: lets another script load the functions without the window.
if PITCH_CONTOUR_TEST then
  return { opt = opt, DEFAULTS = DEFAULTS, new_voice = new_voice, analyse = analyse, refresh = refresh,
    shift_curve = shift_curve, volume_curve = volume_curve, filter_curve = filter_curve, eq_curves = eq_curves, fit_target = fit_target,
    without_envelopes = without_envelopes, apply = apply, calibrate = calibrate, guess_param = guess_param,
    hz_of = hz_of, st_of = st_of, HOP_S = HOP_S, simplify = simplify }
end

---------------------------------------------------------------------------
-- Window
---------------------------------------------------------------------------
if not reaper.APIExists("ImGui_GetBuiltinPath") then
  reaper.MB("This script needs the ReaImGui extension (install it with ReaPack).", SCRIPT_NAME, 0)
  return
end
package.path = reaper.ImGui_GetBuiltinPath() .. "/?.lua"
local ImGui = require "imgui" "0.10"
local ctx = ImGui.CreateContext(SCRIPT_NAME)

local source, targets = nil, {}
local fxsel = {}
local job, progress = nil, 0
local apply_when_ready = false
local status, status_ok = "Select the reference and the target item(s) together, then click Transfer selected items (reference = top track, or leftmost).", true
local COL_VOICE, COL_ROBOT, COL_SHIFT, COL_HPF = 0x59BFFFFF, 0x9A9A9AFF, 0xFFA633FF, 0x7FD36BFF
local COL_EQ3 = 0xD98CFFFF

local function set_status(ok, msg) status_ok, status = ok, msg end

local function selected_audio_items()
  local out = {}
  for i = 0, reaper.CountSelectedMediaItems(0) - 1 do
    local it = reaper.GetSelectedMediaItem(0, i)
    local tk = reaper.GetActiveTake(it)
    if tk and not reaper.TakeIsMIDI(tk) then out[#out + 1] = it end
  end
  return out
end

local function all_voices()
  local out = { source }
  for _, t in ipairs(targets) do out[#out + 1] = t end
  return out
end

-- Analyses everything that is missing or out of date, a slice per UI cycle.
local function start_job()
  local todo = {}
  for _, v in ipairs(all_voices()) do
    if is_stale(v) then
      read_audio(v)
      todo[#todo + 1] = v
    end
  end
  local src, tgts = source, targets
  job = coroutine.create(function()
    for _, v in ipairs(todo) do
      set_status(true, "Analysing " .. v.name .. "...")
      analyse(v)
      coroutine.yield(1)
    end
    if src and src.frames then
      for _, t in ipairs(tgts) do
        if need_spectrum() then set_status(true, "Fitting the filters of " .. t.name .. "...") end
        fit_target(src, t)
      end
    end
    set_status(true, "Analysis done. Adjust the curves, then Apply.")
  end)
end

local function run_job()
  if not job then return end
  local t0 = reaper.time_precise()
  while job and reaper.time_precise() - t0 < 0.03 do
    local ok, p = coroutine.resume(job)
    if not ok then
      set_status(false, "Analysis error: " .. tostring(p))
      job = nil
    elseif coroutine.status(job) == "dead" then job = nil
    else progress = p end
  end
end

local function drop_deleted_items()
  if source and not valid(source) then source = nil end
  for i = #targets, 1, -1 do if not valid(targets[i]) then table.remove(targets, i) end end
end

local function ready()
  if job or not source or #targets == 0 then return false end
  for _, v in ipairs(all_voices()) do if not v.frames then return false end end
  if need_spectrum() then
    if not source.spec then return false end
    for _, t in ipairs(targets) do
      if not (t.spec and t.fit) then return false end
      refresh(source)
      refresh(t)
      if t.fit.key ~= fit_key(source, t) then return false end
    end
  end
  return true
end

-- Reference = the selected item on the highest track (leftmost if they share a track).
local function set_from_selection()
  local items = selected_audio_items()
  if #items < 2 then
    set_status(false, "Select the reference item and at least one target item.")
    return false
  end
  local function rank(it)
    return reaper.GetMediaTrackInfo_Value(reaper.GetMediaItemTrack(it), "IP_TRACKNUMBER"),
      reaper.GetMediaItemInfo_Value(it, "D_POSITION")
  end
  table.sort(items, function(a, b)
    local ta, pa = rank(a)
    local tb, pb = rank(b)
    if ta ~= tb then return ta < tb end
    return pa < pb
  end)
  source, targets = new_voice(items[1]), {}
  source.is_ref = true
  for i = 2, #items do targets[#targets + 1] = new_voice(items[i]) end
  return true
end

local function apply_now()
  for _, v in ipairs(all_voices()) do refresh(v) end
  -- Items that are not lined up in the project: start the curve with each target.
  local note = ""
  if opt.align == 1 then
    for _, t in ipairs(targets) do
      if source_time(source, t, t.len) <= 0 or source_time(source, t, 0) >= source.len then
        opt.align, note = 2, " Not lined up in time: alignment set to Item starts."
        save_settings()
        break
      end
    end
  end
  local ok, msg = apply(source, targets, fxsel)
  set_status(ok, msg .. note)
end

local function slider(label, key, lo, hi, fmt, tip)
  ImGui.SetNextItemWidth(ctx, 220)
  local c, v = ImGui.SliderDouble(ctx, label, opt[key], lo, hi, fmt)
  if c then opt[key] = clamp(v, lo, hi) end
  if tip and ImGui.IsItemHovered(ctx) then ImGui.SetTooltip(ctx, tip) end
  return c
end

local function combo(label, current, names, width)
  ImGui.SetNextItemWidth(ctx, width or 220)
  local picked
  if ImGui.BeginCombo(ctx, label, names[current] or "(choose)") then
    for i, n in ipairs(names) do
      if ImGui.Selectable(ctx, n .. "##" .. i, i == current) then picked = i end
    end
    ImGui.EndCombo(ctx)
  end
  return picked
end

local view = 1 -- tab shown: 1 pitch, 2 volume, 3 filters, 4 EQ

-- What the graph shows for the current tab: scale, grid and curves.
local function graph_data(tgt)
  if view == 1 then
    local pts, err = shift_curve(source, tgt)
    if not pts then return nil, err end
    local span, avg = 7, opt.avg_hz > 0 and st_of(opt.avg_hz) or source.mean
    for _, p in ipairs(pts) do span = math.max(span, math.abs(p[2]) + 1) end
    local grid = {}
    for g = -24, 24, 6 do grid[#grid + 1] = { g, ("%+d"):format(g) } end
    return { lo = -span, hi = span, grid = grid, curves = { { pts, opt.tolerance, COL_SHIFT } },
      ref = function(i) return source.st[i] and source.st[i] - avg end,
      own = function(i) return tgt.mean and tgt.st[i] and tgt.st[i] - tgt.mean end,
      legend = { ("Reference (average %.0f Hz)"):format(hz_of(source.mean)),
        tgt.mean and ("Target (average %.0f Hz)"):format(hz_of(tgt.mean)) or "Target (no pitch)", "Shift to write" } }
  elseif view == 2 then
    local pts, err = volume_curve(source, tgt)
    if not pts then return nil, err end
    local grid = {}
    for g = -36, 12, 12 do grid[#grid + 1] = { g, ("%+d dB"):format(g) } end
    return { lo = -42, hi = 15, grid = grid, curves = { { pts, VOL_TOL, COL_SHIFT } },
      ref = function(i) return source.level[i] end, own = function(i) return tgt.level[i] end,
      legend = { "Reference level", "Target level", "Gain to write" } }
  end
  if not tgt.fit then return nil, "Tick Low-pass, High-pass or 3-band EQ to analyse the spectrum." end
  if view == 4 then
    local eq, err = eq_curves(source, tgt)
    if not eq then return nil, err end
    local span, grid, legend = math.max(opt.eq_r1, opt.eq_r2, opt.eq_r3, 3) + 1, {}, {}
    for g = -18, 18, 6 do grid[#grid + 1] = { g, ("%+d dB"):format(g) } end
    for k, name in ipairs({ "Low", "Mid", "High" }) do
      legend[k + 2] = ("%s %.0f Hz"):format(name, opt["eq_f" .. k])
    end
    return { lo = -span, hi = span, grid = grid, legend = legend, ref = function() end,
      curves = { { eq[1], EQ_TOL, COL_SHIFT }, { eq[2], EQ_TOL, COL_HPF }, { eq[3], EQ_TOL, COL_EQ3 } } }
  end
  local lp, err = filter_curve(source, tgt, "lp")
  local hp = lp and filter_curve(source, tgt, "hp")
  if not hp then return nil, err end
  local grid, curves = {}, {}
  for _, f in ipairs({ 100, 1000, 10000 }) do grid[#grid + 1] = { log2(f), f < 1000 and f .. " Hz" or f // 1000 .. " kHz" } end
  if opt.do_lpf then curves[#curves + 1] = { lp, FILT_TOL, COL_SHIFT } end
  if opt.do_hpf then curves[#curves + 1] = { hp, FILT_TOL, COL_HPF } end
  return { lo = HP_OPEN - 0.2, hi = LP_OPEN + 0.2, grid = grid, curves = curves,
    ref = function(q, i) return opt.do_lpf and source.sounding[q] and tgt.fit.lp[tgt.fit.moment and i or q] end,
    ref2 = function(q, i) return opt.do_hpf and source.sounding[q] and tgt.fit.hp[tgt.fit.moment and i or q] end,
    legend = { "Measured cutoffs", nil, "Low-pass to write", "High-pass to write" } }
end

local function draw_graph()
  local w = math.max(200, (ImGui.GetContentRegionAvail(ctx)))
  local h = 170
  local x, y = ImGui.GetCursorScreenPos(ctx)
  local dl = ImGui.GetWindowDrawList(ctx)
  ImGui.Dummy(ctx, w, h)
  ImGui.DrawList_AddRectFilled(dl, x, y, x + w, y + h, 0x1C1C1CFF)
  if not ready() then ImGui.Text(ctx, " ") return end
  local tgt = targets[1]
  for _, v in ipairs(all_voices()) do refresh(v) end
  local d, err = graph_data(tgt)
  if not d then
    ImGui.DrawList_AddText(dl, x + 8, y + 8, 0xFF8080FF, err)
    ImGui.Text(ctx, " ")
    return
  end
  local function Y(v) return y + h - clamp((v - d.lo) / (d.hi - d.lo), 0, 1) * h end
  for _, g in ipairs(d.grid) do
    if g[1] > d.lo and g[1] < d.hi then
      ImGui.DrawList_AddLine(dl, x, Y(g[1]), x + w, Y(g[1]), g[1] == 0 and 0x606060FF or 0x363636FF)
      ImGui.DrawList_AddText(dl, x + 3, Y(g[1]) - 14, 0x808080FF, g[2])
    end
  end
  -- Measured frames.
  local kx, n = w / tgt.len, math.floor(tgt.len / HOP_S) + 1
  local function dot(t, v, col)
    if v then ImGui.DrawList_AddRectFilled(dl, x + t * kx - 1, Y(v) - 1, x + t * kx + 1, Y(v) + 1, col) end
  end
  for i = 1, n, math.max(1, math.floor(n / w)) do
    local t = (i - 1) * HOP_S
    local q = math.floor(source_time(source, tgt, t) / HOP_S + 1.5)
    if d.own then dot(t, d.own(i), COL_ROBOT) end
    if source.frames[q] then
      dot(t, d.ref(q, i), COL_VOICE)
      if d.ref2 then dot(t, d.ref2(q, i), COL_VOICE) end
    end
  end
  for _, c in ipairs(d.curves) do
    local s = simplify(c[1], c[2])
    for i = 2, #s do
      ImGui.DrawList_AddLine(dl, x + s[i - 1][1] * kx, Y(s[i - 1][2]), x + s[i][1] * kx, Y(s[i][2]), c[3], 1.5)
    end
  end
  local first = true
  for i, col in ipairs({ COL_VOICE, COL_ROBOT, COL_SHIFT, COL_HPF, COL_EQ3 }) do
    if d.legend[i] then
      if not first then ImGui.SameLine(ctx) end
      first = false
      ImGui.TextColored(ctx, col, d.legend[i])
    end
  end
end

-- Returns true when a usable parameter is chosen.
local function draw_fx_choice()
  if not targets[1] then ImGui.TextDisabled(ctx, "Set the target item first.") return false end
  local track = reaper.GetMediaItemTrack(targets[1].item)
  for _, t in ipairs(targets) do
    if reaper.GetMediaItemTrack(t.item) ~= track then
      ImGui.TextColored(ctx, 0xFF8080FF, "Plugin output: all target items must be on the same track.")
      return false
    end
  end
  local names = {}
  for i = 0, reaper.TrackFX_GetCount(track) - 1 do
    local _, n = reaper.TrackFX_GetFXName(track, i)
    names[#names + 1] = n
  end
  -- Forget the choice if the track changed or the chain was reordered.
  if fxsel.track ~= track or fxsel.fx and reaper.TrackFX_GetFXGUID(track, fxsel.fx) ~= fxsel.guid then
    fxsel = { track = track }
  end
  if #names == 0 then ImGui.TextDisabled(ctx, "No plugin on the target track.") return false end
  local p = combo("Plugin", fxsel.fx and fxsel.fx + 1, names, 300)
  if p then
    fxsel = { track = track, fx = p - 1, guid = reaper.TrackFX_GetFXGUID(track, p - 1),
              param = guess_param(track, p - 1), pnames = {} }
    for i = 0, reaper.TrackFX_GetNumParams(track, p - 1) - 1 do
      local _, n = reaper.TrackFX_GetParamName(track, p - 1, i)
      fxsel.pnames[i + 1] = n
    end
  end
  if not fxsel.fx then return false end
  p = combo("Parameter", fxsel.param and fxsel.param + 1, fxsel.pnames, 300)
  if p then fxsel.param, fxsel.cal = p - 1, nil end
  p = combo("Unit", opt.unit, UNITS, 140)
  if p then opt.unit, fxsel.cal = p, nil save_settings() end
  if opt.unit == 6 then
    local c1, c2
    ImGui.SetNextItemWidth(ctx, 70)
    c1, opt.man_lo = ImGui.InputDouble(ctx, "st at minimum", opt.man_lo, 0, 0, "%.1f")
    ImGui.SameLine(ctx)
    ImGui.SetNextItemWidth(ctx, 70)
    c2, opt.man_hi = ImGui.InputDouble(ctx, "st at maximum", opt.man_hi, 0, 0, "%.1f")
    if c1 or c2 then fxsel.cal = nil save_settings() end
  end
  if not fxsel.param then return false end
  if not fxsel.cal then
    local map, unit, stepped = calibrate(track, fxsel.fx, fxsel.param)
    if map then
      fxsel.cal = { usable = true, warn = stepped, text = ("Range %+.1f to %+.1f st (%s)%s"):format(
        map[1][2], map[#map][2], unit, stepped and " - moves in steps: prefer a continuous parameter" or "") }
    else fxsel.cal = { warn = true, text = unit } end
  end
  ImGui.TextColored(ctx, fxsel.cal.warn and 0xFFB060FF or 0x80D080FF, fxsel.cal.text)
  return fxsel.cal.usable
end

local function draw()
  drop_deleted_items()
  ImGui.BeginDisabled(ctx, job ~= nil)
  if ImGui.Button(ctx, "Transfer selected items", -1, 32) and set_from_selection() then
    start_job()
    apply_when_ready = true
  end
  if ImGui.IsItemHovered(ctx) then
    ImGui.SetTooltip(ctx, "Select the reference and the target item(s): analyses them and writes the ticked curves.\nReference = item on the highest track, or the leftmost on the same track.")
  end
  if ImGui.Button(ctx, "Reference = selected item", 190) then
    local it = selected_audio_items()
    if #it ~= 1 then set_status(false, "Select exactly one audio item (glue the reference if it is in several pieces).")
    else
      source = new_voice(it[1])
      source.is_ref = true
      start_job()
    end
  end
  ImGui.SameLine(ctx)
  ImGui.Text(ctx, source and source.name or "-")
  if ImGui.Button(ctx, "Target = selected item(s)", 190) then
    local new = {}
    for _, i in ipairs(selected_audio_items()) do
      if not (source and i == source.item) then new[#new + 1] = new_voice(i) end
    end
    if #new == 0 then set_status(false, "Select the target audio item(s), not the reference.")
    else targets = new start_job() end
  end
  ImGui.SameLine(ctx)
  ImGui.Text(ctx, #targets == 0 and "-" or #targets == 1 and targets[1].name or (#targets .. " items"))
  ImGui.EndDisabled(ctx)

  local ch = false
  local function S(...) ch = slider(...) or ch end
  local function C(label, key)
    local c
    c, opt[key] = ImGui.Checkbox(ctx, label, opt[key])
    ch = ch or c
    return c
  end
  local function compare_choice() -- shared by the filters and the EQ
    ImGui.AlignTextToFramePadding(ctx)
    ImGui.Text(ctx, "Compare with the target's:")
    ImGui.SameLine(ctx)
    if ImGui.RadioButton(ctx, "same moment", opt.tone_match) then opt.tone_match, ch = true, true end
    if ImGui.IsItemHovered(ctx) then ImGui.SetTooltip(ctx, "Best when both say the same line with the same rhythm.\nApplies to the filters and the EQ.") end
    ImGui.SameLine(ctx)
    if ImGui.RadioButton(ctx, "average tone", not opt.tone_match) then opt.tone_match, ch = false, true end
    if ImGui.IsItemHovered(ctx) then ImGui.SetTooltip(ctx, "Adds the tone changes of the reference to those of the target.\nFor different lines or rhythms. Applies to the filters and the EQ.") end
  end
  ImGui.AlignTextToFramePadding(ctx)
  ImGui.Text(ctx, "Transfer:")
  ImGui.SameLine(ctx) C("Pitch", "do_pitch")
  ImGui.SameLine(ctx) C("Volume", "do_volume")
  ImGui.SameLine(ctx)
  C("Low-pass", "do_lpf")
  ImGui.SameLine(ctx)
  C("High-pass", "do_hpf")
  ImGui.SameLine(ctx)
  C("3-band EQ", "do_eq")
  -- A setting or an item position changed: fit again.
  if source and source.frames and targets[1] and not job and not ImGui.IsAnyItemActive(ctx) and not ready() then
    start_job()
  end

  draw_graph()
  if job then ImGui.ProgressBar(ctx, progress) end

  if ImGui.BeginTabBar(ctx, "curves") then
    if ImGui.BeginTabItem(ctx, "Pitch##tab") then
      view = 1
      S("Pitch range scaling", "scale_pct", 0, 300, "%.0f %%", "100% = same intonation, 0% = flat, 200% = exaggerated.")
      S("Maximum deviation", "max_dev", 0, 24, "+/- %.1f st")
      S("Base pitch offset", "base_st", -24, 24, "%.2f st")
      S("Reference average", "avg_hz", 0, 500, opt.avg_hz > 0 and "%.0f Hz" or "measured", "0 = average measured on the reference item.\nSet the same value for every line of a character to keep them consistent.")
      S("Smoothing", "smooth_ms", 0, 200, "%.0f ms")
      if ImGui.RadioButton(ctx, "Relative (target keeps its own pitch)", not opt.absolute) then opt.absolute, ch = false, true end
      ImGui.SameLine(ctx)
      if ImGui.RadioButton(ctx, "Absolute (target takes the reference pitch)", opt.absolute) then opt.absolute, ch = true, true end
      ImGui.SeparatorText(ctx, "Detection")
      S("Confidence threshold", "threshold", 0.05, 0.6, "%.2f", "Higher: keeps more frames as voiced (breathy or rough voice).\nLower: only very clean pitch.")
      S("Lowest pitch", "fmin", 50, 200, "%.0f Hz")
      local range_changed = ImGui.IsItemDeactivatedAfterEdit(ctx)
      S("Highest pitch", "fmax", 201, 1000, "%.0f Hz")
      range_changed = ImGui.IsItemDeactivatedAfterEdit(ctx) or range_changed
      if range_changed then start_job() end
      C("Automatic range", "auto_range")
      if ImGui.IsItemHovered(ctx) then
        ImGui.SetTooltip(ctx, "Finds the range each voice really uses, between the two limits above, then searches only there.\nAvoids octave errors. Turn it off if an extreme rise or fall is missed.")
      end
      if opt.auto_range and source and source.lo then
        ImGui.SameLine(ctx)
        ImGui.TextDisabled(ctx, ("reference: %.0f-%.0f Hz"):format(source.lo, source.hi))
      end
      ImGui.SeparatorText(ctx, "Write to")
      if ImGui.RadioButton(ctx, "Take pitch envelope", opt.output == 1) then opt.output, ch = 1, true end
      ImGui.SameLine(ctx)
      if ImGui.RadioButton(ctx, "Plugin parameter", opt.output == 2) then opt.output, ch = 2, true end
      if opt.output == 1 then C("Use elastique Soloist (best for a single voice)", "soloist")
      else draw_fx_choice() end
      S("Point tolerance", "tolerance", 0.01, 0.5, "%.2f st", "Higher = fewer envelope points, easier to edit.")
      ImGui.EndTabItem(ctx)
    end
    if ImGui.BeginTabItem(ctx, "Volume##tab") then
      view = 2
      S("Amount##vol", "vol_pct", 0, 200, "%.0f %%", "100% = same dynamics as the reference, 0% = none.")
      S("Deepest cut", "vol_cut", 0, 60, "-%.0f dB", "How far the target goes down in the pauses of the reference.")
      S("Highest boost", "vol_boost", 0, 6, "+%.1f dB")
      S("Smoothing##vol", "vol_smooth", 0, 300, "%.0f ms")
      if ImGui.RadioButton(ctx, "Add to the target's dynamics", not opt.vol_match) then opt.vol_match, ch = false, true end
      ImGui.SameLine(ctx)
      if ImGui.RadioButton(ctx, "Replace them", opt.vol_match) then opt.vol_match, ch = true, true end
      ImGui.TextDisabled(ctx, "Written to the take volume envelope.")
      ImGui.EndTabItem(ctx)
    end
    if ImGui.BeginTabItem(ctx, "Filters##tab") then
      view = 3
      S("Amount##filt", "filt_pct", 0, 100, "%.0f %%", "0% = filters fully open.")
      S("Low-pass never below", "lp_min", 200, 10000, "%.0f Hz")
      S("High-pass never above", "hp_max", 50, 4000, "%.0f Hz", "High values follow the hiss of S and T sounds.")
      S("Smoothing##filt", "filt_smooth", 0, 500, "%.0f ms")
      compare_choice()
      ImGui.TextDisabled(ctx, "Written to the Pro-Q 4 \"Contour Filters\", added at the end of the target track's FX chain.")
      ImGui.EndTabItem(ctx)
    end
    if ImGui.BeginTabItem(ctx, "EQ##tab") then
      view = 4
      S("Amount##eq", "eq_pct", 0, 150, "%.0f %%", "100% = as close as three bands can get to the reference.")
      for k, b in ipairs({ { "Low band", 80, 500 }, { "Mid band", 500, 2000 }, { "High band", 2000, 10000 } }) do
        S(b[1], "eq_f" .. k, b[2], b[3], "%.0f Hz", "Fixed centre frequency; only the gain moves.")
        S(b[1] .. " range", "eq_r" .. k, 0, 18, "+/- %.1f dB", "Largest boost or cut. 0 = band not used.")
      end
      S("Smoothing##eq", "eq_smooth", 0, 500, "%.0f ms", "Lower follows each sound, higher only the overall tone.")
      compare_choice()
      ImGui.TextDisabled(ctx, "Written to bands 3 to 5 of the Pro-Q 4 \"Contour Filters\" (gain only).")
      ImGui.EndTabItem(ctx)
    end
    ImGui.EndTabBar(ctx)
  end

  ImGui.SeparatorText(ctx, "All curves")
  local p = combo("Alignment", opt.align, { "Project time", "Item starts", "Fit speech start/end" })
  if p then opt.align, ch = p, true end
  S("Curve timing", "nudge_ms", -200, 200, "%+.0f ms", "Negative = earlier. Elastique and ReaPitch react about 15-20 ms late.")
  S("Level gate", "gate_db", -80, -10, "%.0f dB", "Quieter than this, compared to the loudest part: treated as silence.")
  if ch then save_settings() end

  ImGui.BeginDisabled(ctx, not ready())
  if ImGui.Button(ctx, "Apply", 120) then
    start_job() -- only reads again the items trimmed or stretched since the analysis
    apply_when_ready = true
  end
  ImGui.EndDisabled(ctx)
  ImGui.SameLine(ctx)
  if ImGui.Button(ctx, "Defaults") then
    for k, d in pairs(DEFAULTS) do opt[k] = d end
    fxsel.cal = nil
    save_settings()
    start_job()
  end
  ImGui.PushStyleColor(ctx, ImGui.Col_Text, status_ok and 0xC8C8C8FF or 0xFF9090FF)
  ImGui.TextWrapped(ctx, status)
  ImGui.PopStyleColor(ctx)
end

local function loop()
  run_job()
  if apply_when_ready and not job then
    apply_when_ready = false
    drop_deleted_items()
    if ready() then apply_now() end
  end
  ImGui.SetNextWindowSize(ctx, 560, 880, ImGui.Cond_FirstUseEver)
  local visible, open = ImGui.Begin(ctx, SCRIPT_NAME, true)
  if visible then
    draw()
    ImGui.End(ctx)
  end
  if open then reaper.defer(loop) end
end
reaper.defer(loop)
