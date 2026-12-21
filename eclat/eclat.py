#!/usr/bin/env python3
"""Eclat: pitches a sound down (varispeed), then rebuilds the lost high end from the sound itself.
Usage: python eclat.py input.wav output.wav --semitones -24 --eclat 30 [--seed 0]
       [--start 1.5 --duration 3.0]   process only part of the file (seconds)
       [--status file.txt]            status file read by the REAPER script
       [--layers]                     also writes output_pitched.wav and output_highs.wav (32-bit float):
                                      their sum is exactly the render; set the highs level with a fader
       [--material body|harmonic|grains|mix]  where the highs come from (default: body)
       [--junction]                   fills the dip where body and highs meet (experimental)
       [--slope wide|last]            where the natural slope is measured (default: wide)
eclat 0   = extends the natural slope of the pitched-down sound (bigger object)
eclat 100 = restores the high-end balance of the original (same brightness as before the pitch)
Version 3: the highs are taken from the PITCHED-DOWN sound itself (its last band, copied upwards,
SBR principle), so they keep the attacks and sharp crackles of the body. They are only added above
the end of the real content. The extended slope never rises; more than one octave above the end of
the content, the added highs roll off at 12 dB per octave.
--material harmonic (test): the same highs transposed by octaves instead of shifted, so that
harmonics stay harmonic on pitched sounds (voices, resonant objects).
"""
import sys

def _status(text):
    """Writes the processing status for the REAPER script (--status), if requested."""
    if '--status' in sys.argv:
        i = sys.argv.index('--status')
        if i+1 < len(sys.argv):
            try:
                tmp = sys.argv[i+1]+'.tmp'
                with open(tmp, 'w', encoding='utf-8') as f: f.write(text)
                import os; os.replace(tmp, sys.argv[i+1])
            except OSError as e:
                print('status not written:', e, file=sys.stderr)

if __name__ == '__main__': _status('running\nloading Python')
try:
    import argparse, traceback, os
    import numpy as np, soundfile as sf
    from scipy.signal import butter, sosfiltfilt, resample, oaconvolve, hilbert
except ImportError as e:
    _status(f"error\nMissing Python module: {e.name}\nInstall it: python3 -m pip install numpy scipy soundfile")
    raise

erb = lambda f: 21.4*np.log10(1+.00437*f)
ierb = lambda e: (10**(e/21.4)-1)/.00437
HOP = .002                                   # analysis step at the output (s)

def band(x, a, b, sr):
    hi = min(b, sr*.495)
    return sosfiltfilt(butter(3, [a, hi], 'bandpass', fs=sr, output='sos'), x)

def smooth(e, n):
    if n < 2: return e
    k = np.hanning(n+2)[1:-1]; k /= k.sum()
    p = len(k)
    return oaconvolve(np.pad(e, p, mode='edge'), k, 'same')[p:-p]   # same result as direct convolution, via FFT

def energy(y, sr, step, win):
    """Smoothed energy of y, sampled every `step` seconds."""
    e = smooth(y**2, int(win*sr))
    i = np.arange(0, len(y)/sr, step)*sr
    return np.interp(i, np.arange(len(y)), e)+1e-14

def pitch_down(x, r):
    """Varispeed: r times longer, r times lower, without aliasing."""
    m = 2048; z = np.r_[np.zeros(m), x, np.zeros(m)]
    y = resample(z, int(round(len(z)*r)))
    return y[int(round(m*r)):int(round(m*r))+int(round(len(x)*r))]

def content_ceiling(x, sr):
    """Frequency where the real content of the original ends.
    Smoothed average spectrum; searching from the top, the last point clearly above the floor
    (noise, dither or the anti-aliasing filter cutoff)."""
    n = 4096; w = np.hanning(n)
    if len(x) < n: x = np.r_[x, np.zeros(n-len(x))]
    S = np.mean([np.abs(np.fft.rfft(x[i:i+n]*w))**2 for i in range(0, len(x)-n+1, n//2)], 0)
    f = np.fft.rfftfreq(n, 1/sr); D = 10*np.log10(smooth(S, 25)+1e-20)
    top = f > sr*.25
    floor = D[top].min() if top.any() else D.min()           # noise, dither or bottom of the cutoff
    threshold = min(max(floor+10, D.max()-95), D.max()-20)
    ok = np.flatnonzero(D > threshold)
    return min(f[ok[-1]], sr*.47) if len(ok) else sr*.47

def grains(x, sr, r, N, f0, rng, L=.016, step=.004, jitter=.018, tries=5):
    """Real grains of the original, at their original pitch, placed at the matching time of the slowed sound.
    Among a few neighbours, keeps the one with the most high end. (Material of version 2.)"""
    h = sosfiltfilt(butter(4, f0, 'highpass', fs=sr, output='sos'), x)
    n = int(L*sr)//2*2; w = np.hanning(n); c = np.r_[0, np.cumsum(h**2)]
    out = np.zeros(N+2*n); p = int(step*sr)
    for t in range(0, N, p):
        q = (t/r+rng.uniform(-jitter, jitter, tries)*sr-n/2).astype(int)
        q = np.clip(q, 0, max(0, len(x)-n))
        s = q[np.argmax(c[np.minimum(q+n, len(x))]-c[q])]
        g = h[s:s+n]
        out[t:t+len(g)] += g*w[:len(g)]
    return out[n//2:n//2+N]

def body_highs(y, sr, gap, top):
    """Highs taken from the PITCHED-DOWN sound itself (SBR principle): its last band still present,
    copied upwards by successive frequency shifts. They inherit the attacks and the fine motion
    of the body. The shift is done in the FFT domain: no aliasing."""
    a, b = gap*.5, gap*.95; w = b-a
    src = band(y, a, b, sr)
    n = len(src); X = np.fft.rfft(src); out = np.zeros(n)
    k = 1
    while a+k*w < min(top, sr*.48):
        d = int(round(k*w*n/sr)); Y = np.zeros_like(X); Y[d:] = X[:len(X)-d]
        out += np.fft.irfft(Y, n); k += 1
    return out

def harmonic_highs(y, sr, gap, top):
    """Highs from the PITCHED-DOWN sound, transposed up by octaves: the analytic signal z of its
    last octave is squared (phase doubled: one octave up), then again for the next octave.
    Harmonics of f0 stay on harmonics of f0 (body_highs shifts them by a fixed number of Hz, which
    can sound metallic on pitched sounds). No analysis window, so attacks stay in place.
    Squaring also squares the envelope; dividing by sqrt(envelope * envelope smoothed over 10 ms)
    keeps crackles about as sharp as the source (measured: dividing by the envelope alone blurred
    them, not dividing at all made them far too spiky)."""
    a, b = gap*.475, gap*.95
    cur = band(y, a, b, sr); out = np.zeros(len(y))
    while a*2 < min(top, sr*.48):
        z = hilbert(cur); m = np.abs(z)
        slow = np.sqrt(np.maximum(smooth(m**2, int(.01*sr)), 0))
        g = np.sqrt(m*slow)
        d = np.real(z*z)/(g+1e-9*g.max()+1e-30)
        a, b = a*2, b*2
        cur = band(d, a, min(b, sr*.49), sr); out += cur
    return out

def junction_eq(y, H, sr, gap, a=.8, b=1.3):
    """Body / highs junction: the top of the pitched-down sound rolls off gradually (anti-aliasing
    filters) while the added highs rise. FIXED equalisation of the highs, limited to [a*gap, b*gap],
    so that body + highs follow a continuous curve (straight in dB on a log scale) between both edges."""
    from scipy.signal import welch
    nper = min(len(y), 16384)
    f, Py = welch(y, sr, nperseg=nper); _, Ph = welch(H, sr, nperseg=nper)
    fa, fb = a*gap, min(b*gap, sr*.49)
    z = (f >= fa) & (f <= fb)
    if z.sum() < 4 or Ph[z].max() <= 0: return H
    sm = lambda v: smooth(v, max(3, int(z.sum()/12)))
    Pt = sm(Py+Ph)
    ia, ib = np.flatnonzero(z)[[0, -1]]
    da = 10*np.log10(Pt[max(ia-3, 0):ia+3].mean()+1e-30); db = 10*np.log10(Pt[ib-3:ib+3].mean()+1e-30)
    u = (np.log2(f[z])-np.log2(fa))/(np.log2(fb)-np.log2(fa))
    target = 10**((da+(db-da)*u)/10)                          # wanted total in the zone
    need = np.maximum(target-sm(Py)[z], 0)
    g = np.ones_like(f); g[z] = np.sqrt(need/(sm(Ph)[z]+1e-30))
    g[z] = np.clip(g[z], 0, 4)                                # at most +12 dB
    G = np.interp(np.fft.rfftfreq(len(H), 1/sr), f, g)
    return np.fft.irfft(np.fft.rfft(H)*G, len(H))

def reconstruct(x, sr, semitones, eclat, seed=0, info=None, material='body', junction=False, slope_range='wide'):
    """Returns (pitched-down sound, added highs); their sum is the render."""
    r = 2**(-semitones/12); y = pitch_down(x, r); N = len(y)
    top = content_ceiling(x, sr); gap = top/r                # end of the content after pitching down
    f0 = max(800., gap)                                      # only rebuild above the real content
    nb = max(4, int(round((erb(top)-erb(f0))/.9))); bd = ierb(np.linspace(erb(f0), erb(top), nb+1))
    if material == 'grains':
        M = grains(x, sr, r, N, f0*.8, np.random.default_rng(seed))
    else:
        Mb = harmonic_highs(y, sr, gap, top) if material == 'harmonic' else body_highs(y, sr, gap, top)
        if material in ('body', 'harmonic'): M = Mb
        else:   # mix: texture of the original + coherence of the body
            Mg = grains(x, sr, r, N, f0*.8, np.random.default_rng(seed)); beta = .5
            hp = lambda z: np.sqrt((band(z, gap, min(top, sr*.47), sr)**2).mean())+1e-12
            M = Mb/hp(Mb) + beta*Mg/hp(Mg)
    T = int(np.ceil(N/sr/HOP))
    # natural slope of the pitched-down sound, instant by instant, then one weighted value
    # slope_range 'wide': measured from gap/5 (about 2.3 octaves below the gap); 'last': from gap/2,
    # the last octave only (follows sounds whose spectrum keeps steepening towards the top)
    bp = ierb(np.linspace(erb(gap/2 if slope_range == 'last' else gap/5), erb(gap*.85), 8)); fp = np.log2(np.sqrt(bp[1:]*bp[:-1]))
    P = np.array([10*np.log10(energy(band(y, a, b, sr), sr, HOP, .03)[:T]/(b-a)) for a, b in zip(bp[:-1], bp[1:])])
    u = fp-fp.mean(); pi_ = (u[:, None]*(P-P.mean(0))).sum(0)/(u**2).sum(); w_ = 10**(P.max(0)/10)*(P.max(0) > P.max()-40); slope = np.clip((pi_*w_).sum()/w_.sum(), -45, 0)          # never a rising slope
    # fine motion of the big object: that of its last octave still present
    yo = energy(band(y, gap*.45, gap*.9, sr), sr, HOP, .006)[:T]; fy = 10*np.log10(yo/smooth(yo, int(.03/HOP)))
    a = eclat/100; H = np.zeros(N); tt = np.arange(N); ti = np.arange(T)*HOP*sr
    for lo, hi in zip(bd[:-1], bd[1:]):
        fc = np.log2(np.sqrt(lo*hi))
        nat = P[-1]+slope*(fc-fp[-1])                        # density (dB/Hz): extension of the big object
        o = energy(band(x, lo, hi, sr), sr, HOP/r, .003)     # same band in the original, stretched with the sound
        o = np.interp(np.arange(T), np.arange(len(o)), o)
        # fine motion: that of the original high end, brought to the wanted level
        slow = smooth(o, int(.03/HOP)); fine = 10*np.log10(o/slow)
        ori = 10*np.log10(slow/(hi-lo))
        rolloff = -12*max(0., fc-np.log2(2*gap))              # more than one octave above the gap: -12 dB/oct
        target = 10**(((1-a)*nat+a*ori+(1-a)*fy+a*fine+rolloff)/10)*(hi-lo)
        present = energy(band(y, lo, hi, sr), sr, HOP, .006)[:T]
        missing = np.maximum(target-present, 0)
        mb = band(M, lo, hi, sr); e = energy(mb, sr, HOP, .006)[:T]
        g = np.sqrt(missing/(e+1e-7*e.max()))
        b = mb*np.interp(tt, ti, g)
        c = np.sqrt(missing/(energy(b, sr, HOP, .006)[:T]+1e-3*missing.max()+1e-14))  # one correction pass
        H += b*np.interp(tt, ti, np.clip(c, .5, 2))
    if junction: H = junction_eq(y, H, sr, gap)
    if info is not None: info.update(ceiling=top, gap=gap, bands=nb)
    return y, H

def _channel(job):
    c, sr, st, ec, sd, mt, jc, sl = job; i = {}
    y, H = reconstruct(c, sr, st, ec, sd, i, mt, jc, sl); return y, H, i

def _write(path, Y, sr, subtype):
    tmp = path+'.part.wav'; sf.write(tmp, Y, sr, subtype=subtype); os.replace(tmp, path)

def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('input'); p.add_argument('output')
    p.add_argument('--semitones', type=float, default=-12); p.add_argument('--eclat', type=float, default=30)
    p.add_argument('--seed', type=int, default=0, help='another seed = another variation (grains/mix only)')
    p.add_argument('--start', type=float, default=0., help='start of the excerpt in the file (s)')
    p.add_argument('--duration', type=float, default=0., help='length of the excerpt (s); 0 = to the end')
    p.add_argument('--status', help='status file (running / ok / error) for REAPER')
    p.add_argument('--material', choices=['body', 'harmonic', 'grains', 'mix'], default='body',
                   help='where the highs come from: body = pitched-down sound shifted up (default), '
                        'harmonic = pitched-down sound transposed by octaves, grains = original, mix')
    p.add_argument('--junction', action='store_true', help='fill the dip where body and highs meet (experimental)')
    p.add_argument('--slope', choices=['wide', 'last'], default='wide',
                   help='where the natural slope is measured: wide = about 2.3 octaves below the gap (default), '
                        'last = last octave only (test: darker on sounds whose spectrum steepens towards the top)')
    p.add_argument('--layers', action='store_true', help='also write the pitched-down sound and the highs alone (32-bit float)')
    a = p.parse_args()
    if a.semitones >= 0: p.error('--semitones must be negative')
    if not 0 <= a.eclat <= 100: p.error('--eclat must be between 0 and 100')
    sr = sf.info(a.input).samplerate
    d = int(round(a.start*sr)); n = int(round(a.duration*sr)) if a.duration > 0 else -1
    X, sr = sf.read(a.input, start=d, frames=n, always_2d=True)
    if len(X) < sr*.05: raise ValueError('excerpt too short (under 50 ms)')
    _status(f'running\nprocessing {X.shape[1]} channel(s)')
    jobs = [(c, sr, a.semitones, a.eclat, a.seed, a.material, a.junction, a.slope) for c in X.T]
    if len(jobs) > 1:
        from concurrent.futures import ProcessPoolExecutor        # channels in parallel: same result
        with ProcessPoolExecutor(min(len(jobs), os.cpu_count() or 1)) as p: res = list(p.map(_channel, jobs))
    else:
        res = [_channel(jobs[0])]
    Yd = np.array([y for y, H, i in res]).T; Ya = np.array([H for y, H, i in res]).T; i = res[-1][2]
    Y = Yd+Ya; pk = np.abs(Y).max(); g = .98/pk if pk > .98 else 1.
    _write(a.output, Y*g, sr, 'PCM_24')
    if a.layers:
        base = a.output[:-4] if a.output.lower().endswith('.wav') else a.output
        _write(base+'_pitched.wav', Yd*g, sr, 'FLOAT'); _write(base+'_highs.wav', Ya*g, sr, 'FLOAT')
    msg = (f"original content up to {i['ceiling']:.0f} Hz; after pitching down {i['gap']:.0f} Hz; "
           f"rebuilt over {i['bands']} bands")
    print(msg); _status('ok\n'+msg)

if __name__ == '__main__':
    try: main()
    except SystemExit as e:
        if e.code not in (0, None): _status('error\nArguments rejected (see the console)')
        raise
    except Exception:
        _status('error\n'+traceback.format_exc()); raise
