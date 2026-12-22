#!/usr/bin/env python3
"""Eclat listening bench: compares Eclat versions against a TRUE reference.

Needs a high-resolution recording (88.2 kHz or more) that really contains ultrasound.
  input     = the excerpt converted to 48 kHz (what Eclat normally gets)
  reference = the full-resolution excerpt pitched down, then converted to 48 kHz
              (real ultrasound brought into the audible range)
All files are loudness matched (K-weighted, BS.1770 filters) and written as 48 kHz 32-bit float WAV,
plus summary.csv with objective measurements, read by the REAPER bench script.

Usage: python bench.py source.wav out_dir --semitones -24 --eclat 30 [--start 0 --duration 0]
                       [--blind] [--seed 0] [--status file.txt]
The reference is only reliable up to (end of what the microphone recorded) / (pitch factor).
"""
import sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from eclat import _status

if __name__ == '__main__': _status('running\nloading Python')
try:
    import argparse, traceback, csv, random
    from fractions import Fraction
    from concurrent.futures import ProcessPoolExecutor
    import numpy as np, soundfile as sf
    from scipy.signal import resample_poly, lfilter, welch, butter, sosfiltfilt
    from scipy.stats import kurtosis
    import eclat
except ImportError as e:
    _status(f"error\nMissing Python module: {e.name}\nInstall it: python3 -m pip install numpy scipy soundfile")
    raise

SR = 48000
# Versions compared (the first is the hidden anchor: Eclat must always beat it) on the bench. Edit this list to test other settings.
VERSIONS = [
    ('pitched only',                  dict(kind='pitched')),
    ('v3',                            dict(material='body', junction=False)),
    ('v3 + junction',                 dict(material='body', junction=True)),
    ('v3 + junction, highs -4 dB',    dict(material='body', junction=True, highs_db=-4)),
    ('v2 grains, old',                dict(material='grains', junction=False)),
    ('harmonic + junction',           dict(material='harmonic', junction=True)),
    ('v3 + junction, last-oct slope', dict(material='body', junction=True, slope_range='last')),
]
# Options: material body|harmonic|grains|mix, junction True/False, highs_db (gain on the added highs),
# eclat_scale (multiplies the Eclat setting chosen in the dialog), slope_range wide|last.

def to48(x, sr):
    q = Fraction(SR, int(sr)).limit_denominator(1000)
    return resample_poly(x, q.numerator, q.denominator, axis=0)

def kblocks(x):
    """K-weighted energy (ITU-R BS.1770 filters) of 400 ms blocks, 100 ms apart, at 48 kHz."""
    x = np.atleast_2d(x.T).T
    b1, a1 = [1.53512485958697, -2.69169618940638, 1.19839281085285], [1, -1.69065929318241, .73248077421585]
    b2, a2 = [1., -2., 1.], [1, -1.99004745483398, .99007225036621]
    y = lfilter(b2, a2, lfilter(b1, a1, x, axis=0), axis=0)
    n, h = int(.4*SR), int(.1*SR)
    if len(y) < n: return np.array([(y**2).mean(0).sum()])
    return np.array([(y[i:i+n]**2).mean(0).sum() for i in range(0, len(y)-n+1, h)])

def loudness(x, keep):
    """Loudness (LUFS scale) over the blocks `keep`, the same for every file.
    BS.1770 gating is not used: on short impacts it depends on the noise floor and can mismatch
    two files that differ only by their hiss (seen: 1.7 dB)."""
    return -.691+10*np.log10(kblocks(x)[keep].mean()+1e-20)

def _job(a):
    c, st, ec, seed, opts = a
    if opts.get('kind') == 'pitched':
        return eclat.pitch_down(c, 2**(-st/12))
    y, H = eclat.reconstruct(c, SR, st, ec*opts.get('eclat_scale', 1), seed, None, opts['material'], opts['junction'],
                             opts.get('slope_range', 'wide'))
    return y+H*10**(opts.get('highs_db', 0)/20)

def measures(z, T, gap, zone):
    """Objective measurements of z against the reference T (mono), in the reliable zone."""
    lo, hi = zone
    if hi < lo*1.15: return dict(energy_db='', junction_dip_db='', motion='', sparseness='')
    f, PT = welch(T, SR, nperseg=16384); _, PZ = welch(z, SR, nperseg=16384)
    k = (f >= lo) & (f <= hi)
    energy_db = 10*np.log10(PZ[k].sum()/PT[k].sum())
    dips = []; c = .8*gap
    while c < min(1.3*gap, hi):
        m = (f >= c*2**(-1/48)) & (f < c*2**(1/48))
        if m.any() and PT[m].sum() > 0: dips.append(max(-60., 10*np.log10(PZ[m].sum()/PT[m].sum()+1e-30)))
        c *= 2**(1/24)
    env = lambda s: 10*np.log10(eclat.energy(eclat.band(s, lo, hi, SR), SR, .002, .002))
    eT, eZ = env(T), env(z); mk = eT > eT.max()-40
    fine = lambda e: e-eclat.smooth(e, 25)
    motion = np.corrcoef(fine(eZ)[mk], fine(eT)[mk])[0, 1]
    def kurt(s):
        h = sosfiltfilt(butter(4, [lo, hi], 'bandpass', fs=SR, output='sos'), s); n = int(.02*SR)
        fr = h[:len(h)//n*n].reshape(-1, n); e = (fr**2).mean(1); keep = e > e.max()*1e-4
        return np.median(kurtosis(fr[keep], axis=1, fisher=False))
    return dict(energy_db=round(energy_db, 1), junction_dip_db=round(min(dips), 1) if dips else '',
                motion=round(motion, 2), sparseness=round(kurt(z)/kurt(T), 2))

def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('source'); p.add_argument('out_dir')
    p.add_argument('--semitones', type=float, default=-24); p.add_argument('--eclat', type=float, default=30)
    p.add_argument('--start', type=float, default=0.); p.add_argument('--duration', type=float, default=0.)
    p.add_argument('--blind', action='store_true', help='candidates named A, B, C... in random order')
    p.add_argument('--seed', type=int, default=0)
    p.add_argument('--status')
    a = p.parse_args()
    if a.semitones >= 0: p.error('--semitones must be negative')
    sr = sf.info(a.source).samplerate
    if sr < 88200:
        raise ValueError(f'The source is {sr} Hz. The bench needs 88.2 kHz or more, with real ultrasound, '
                         'to build a true reference.')
    d = int(round(a.start*sr)); n = int(round(a.duration*sr)) if a.duration > 0 else -1
    X, sr = sf.read(a.source, start=d, frames=n, always_2d=True)
    if len(X) < sr*.1: raise ValueError('excerpt too short (under 100 ms)')
    os.makedirs(a.out_dir, exist_ok=True)
    r = 2**(-a.semitones/12)
    x = to48(X, sr)                                                     # what Eclat gets
    _status('running\nbuilding the true reference')
    T = to48(np.array([eclat.pitch_down(c, r) for c in X.T]).T, sr)    # real ultrasound, pitched down
    _status(f'running\nprocessing {len(VERSIONS)} versions x {x.shape[1]} channel(s)')
    jobs = [(c, a.semitones, a.eclat, a.seed, o) for _, o in VERSIONS for c in x.T]
    with ProcessPoolExecutor(min(len(jobs), os.cpu_count() or 1)) as ex: res = list(ex.map(_job, jobs))
    nch = x.shape[1]; N = min([len(T)]+[len(z) for z in res])
    cands = [(name, np.array(res[i*nch:(i+1)*nch]).T[:N]) for i, (name, _) in enumerate(VERSIONS)]
    T = T[:N]
    _status('running\nmeasuring and loudness matching')
    gap = eclat.content_ceiling(x.mean(1), SR)/r
    true_top = min(eclat.content_ceiling(X.mean(1), sr)/r, SR/2*.95)
    zone = (gap*1.05, true_top)
    if np.abs(T).max() < 1e-4: raise ValueError('The excerpt is silent. Select a part of the item with sound.')
    kb = kblocks(T); keep = kb > kb.max()*1e-3           # blocks where the reference is within 30 dB of its loudest
    LT = loudness(T, keep); rows = []
    warn = '; WARNING: very quiet excerpt (under -70 LUFS), results unreliable' if LT < -70 else ''
    order = list(range(len(cands)))
    if a.blind: random.Random().shuffle(order)
    allsig = [('REF', 'true reference', T)]+[(chr(65+j) if a.blind else str(j+1), cands[i][0], cands[i][1])
                                             for j, i in enumerate(order)]
    gains = []
    for lab, name, z in allsig:
        L = loudness(z, keep); gains.append(10**((LT-L)/20)); rows.append([lab, name, L-LT])
    peak = max(np.abs(z*g).max() for (_, _, z), g in zip(allsig, gains))
    common = min(1., 10**(-1/20)/peak)                                  # max peak -1 dBFS
    with open(os.path.join(a.out_dir, 'summary.csv'), 'w', newline='', encoding='utf-8') as fh:
        w = csv.writer(fh, delimiter=';')
        w.writerow(['label', 'version', 'file', 'loudness_lu', 'energy_db', 'junction_dip_db', 'motion', 'sparseness'])
        for (lab, name, z), g, row in zip(allsig, gains, rows):
            fn = f'bench_{lab}.wav' if a.blind or lab == 'REF' else f'bench_{lab}_{name.replace(" ", "_").replace(",", "")}.wav'
            sf.write(os.path.join(a.out_dir, fn), z*g*common, SR, subtype='FLOAT')
            m = measures((z*g).mean(1), T.mean(1), gap, zone) if lab != 'REF' else dict(energy_db=0, junction_dip_db=0, motion=1, sparseness=1)
            w.writerow([lab, name, fn, round(row[2], 1), m['energy_db'], m['junction_dip_db'], m['motion'], m['sparseness']])
    msg = (f'reference reliable up to {true_top:.0f} Hz; Eclat rebuilds from {gap:.0f} Hz; '
           f'measured zone {zone[0]:.0f}-{zone[1]:.0f} Hz'+warn)
    print(msg); _status('ok\n'+msg)

if __name__ == '__main__':
    try: main()
    except SystemExit as e:
        if e.code not in (0, None): _status('error\nArguments rejected (see the console)')
        raise
    except Exception:
        _status('error\n'+traceback.format_exc()); raise
