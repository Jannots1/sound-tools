"""Test avec vraie reference : un enregistrement 96 kHz qui contient de vrais ultrasons.
Entree = l'extrait ramene a 48 kHz ; reference = l'extrait 96 kHz descendu puis ramene a 48 kHz.
Usage : python tests/test_co100k.py son_96k.wav [debut_s ...]   (extraits de 6 s)
Mesures dans la zone verifiable : ecart moyen / ecart absolu (dB, mediane des trames) / correlation,
puis ecart en ENERGIE par bande (sensible aux moments forts) et ecart de loudness si pyloudnorm est installe.
"""
import sys, os; sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
from eclat import *
from scipy.signal import resample_poly, welch
from concurrent.futures import ProcessPoolExecutor
DUR = 6.0; EC = (0, 30, 50, 100); SRC = sys.argv[1] if len(sys.argv) > 1 else ''
BANDES = [(3000, 6000), (6000, 9000), (9000, 12000), (12000, 16000)]
def spec(z):
    f, P = welch(z, 48000, nperseg=8192); b = P[(f >= 250) & (f < 3000)].sum()
    return np.array([10*np.log10(P[(f >= a) & (f < c)].sum()/b + 1e-30) for a, c in BANDES])
def un(job):
    t0, st = job; x96, sr96 = sf.read(SRC, start=int(t0*96000), frames=int(DUR*96000))
    if x96.ndim > 1: x96 = x96.mean(1)
    x = resample_poly(x96, 1, 2); sr = 48000; g = 1/np.abs(x).max(); x *= g; x96 *= g; r = 2**(-st/12)
    T = resample_poly(descend(x96, r), 1, 2); n = len(T)
    lo = 24000/r*1.06; hi = min(48000/r, 24000)*.95; bs = ierb(np.linspace(erb(lo), erb(hi), 5))
    A = lambda z: np.array([10*np.log10(energie(bande(z, a, b, sr), sr, .01, .02)) for a, b in zip(bs[:-1], bs[1:])])
    va = A(T); mk = va > va.max()-40; R = {}; sT = spec(T)
    try:
        import pyloudnorm as pyln; m = pyln.Meter(48000); lT = m.integrated_loudness(T)
    except ImportError: m = None
    def note(k, z):
        z = z[:n]; za = np.maximum(A(z), va.max()-60); d = (za-np.maximum(va, va.max()-60))[mk]
        R[k] = (d.mean(), np.abs(d).mean(), np.corrcoef(za[mk], va[mk])[0, 1], spec(z)-sT,
                m.integrated_loudness(z)-lT if m else np.nan)
    note('varispeed seul', descend(x, r))
    for e in EC:
        y, H = reconstruit(x, sr, st, e); note(f'eclat {e}', y+H)
    return st, (lo, hi), R
if __name__ == '__main__':
    if not SRC: sys.exit(__doc__)
    starts = [float(a) for a in sys.argv[2:]] or [54.0, 66.0, 81.1, 87.2]
    with ProcessPoolExecutor(4) as p: Z = list(p.map(un, [(s, st) for st in (-24, -12) for s in starts]))
    for st in (-24, -12):
        G = [z for z in Z if z[0] == st]; print(f'== {st} demi-tons, zone verifiable {G[0][1][0]:.0f}-{G[0][1][1]:.0f} Hz')
        print('   bandes energie :', BANDES, '(au-dessus de 12 kHz a -24, la reference est vide : indicatif)')
        for k in G[0][2]:
            v = [g[2][k] for g in G]
            print(f'  {k:16s} {np.median([a[0] for a in v]):+6.1f} / {np.median([a[1] for a in v]):5.1f} / {np.median([a[2] for a in v]):.2f}'
                  f'   energie {" ".join(f"{b:+6.1f}" for b in np.median([a[3] for a in v], 0))}   loudness {np.median([a[4] for a in v]):+5.1f} LU')
