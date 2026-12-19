#!/usr/bin/env python3
"""Eclat : descend un son (varispeed), puis reconstruit l'aigu perdu a partir de l'original.
Usage : python eclat.py entree.wav sortie.wav --demi-tons -24 --eclat 40 [--graine 0]
        [--debut 1.5 --duree 3.0]  ne traiter qu'un extrait du fichier (secondes)
        [--etat fichier.txt]       fichier d'etat lu par le script Reaper
        [--couches]                ecrit aussi sortie_descendu.wav et sortie_aigu.wav (float 32 bits) :
                                   leur somme vaut exactement le rendu ; le niveau de l'aigu se regle au fader
eclat 0   = prolonge la pente naturelle du son descendu (gros objet)
eclat 100 = retrouve l'equilibre aigu de l'original (meme brillance qu'avant le pitch)
        [--matiere corps|grains|melange]  d'ou vient l'aigu (defaut : corps)
Version 3 : l'aigu est tire du son DESCENDU lui-meme (sa derniere bande, recopiee plus haut,
principe SBR) : il garde les attaques et les craquements nets du corps. Il n'est ajoute
qu'au-dessus de la fin du vrai contenu. La pente prolongee ne monte jamais ; au-dela d'une
octave au-dessus de la fin du contenu, l'aigu ajoute decroit de 12 dB par octave.
"""
import sys

def _etat(texte):
    """Ecrit l'etat du traitement pour le script Reaper (--etat), si demande."""
    if '--etat' in sys.argv:
        i = sys.argv.index('--etat')
        if i+1 < len(sys.argv):
            try:
                tmp = sys.argv[i+1]+'.tmp'
                with open(tmp, 'w', encoding='utf-8') as f: f.write(texte)
                import os; os.replace(tmp, sys.argv[i+1])
            except OSError as e:
                print('etat non ecrit :', e, file=sys.stderr)

if __name__ == '__main__': _etat('encours\nchargement de Python')
try:
    import argparse, traceback, os
    import numpy as np, soundfile as sf
    from scipy.signal import butter, sosfiltfilt, resample, oaconvolve
except ImportError as e:
    _etat(f"erreur\nModule Python manquant : {e.name}\nInstallez-le : python3 -m pip install numpy scipy soundfile")
    raise

erb = lambda f: 21.4*np.log10(1+.00437*f)
ierb = lambda e: (10**(e/21.4)-1)/.00437
HOP = .002                                   # pas d'analyse en sortie (s)

def bande(x, a, b, sr):
    hi = min(b, sr*.495)
    return sosfiltfilt(butter(3, [a, hi], 'bandpass', fs=sr, output='sos'), x)

def lisse(e, n):
    if n < 2: return e
    k = np.hanning(n+2)[1:-1]; k /= k.sum()
    p = len(k)
    return oaconvolve(np.pad(e, p, mode='edge'), k, 'same')[p:-p]   # meme calcul, par FFT (rapide)

def energie(y, sr, pas, lis):
    """Energie lissee de y, echantillonnee tous les `pas` secondes."""
    e = lisse(y**2, int(lis*sr))
    i = np.arange(0, len(y)/sr, pas)*sr
    return np.interp(i, np.arange(len(y)), e)+1e-14

def descend(x, r):
    """Varispeed : r fois plus long, r fois plus grave, sans repliement."""
    m = 2048; z = np.r_[np.zeros(m), x, np.zeros(m)]
    y = resample(z, int(round(len(z)*r)))
    return y[int(round(m*r)):int(round(m*r))+int(round(len(x)*r))]

def plafond(x, sr):
    """Frequence ou s'arrete le vrai contenu de l'original.
    Spectre moyen lisse ; on cherche, depuis le haut, le dernier point qui depasse nettement
    le plancher (bruit, dither ou coupure du filtre anti-repliement)."""
    n = 4096; w = np.hanning(n)
    if len(x) < n: x = np.r_[x, np.zeros(n-len(x))]
    S = np.mean([np.abs(np.fft.rfft(x[i:i+n]*w))**2 for i in range(0, len(x)-n+1, n//2)], 0)
    f = np.fft.rfftfreq(n, 1/sr); D = 10*np.log10(lisse(S, 25)+1e-20)
    haut = f > sr*.25
    plancher = D[haut].min() if haut.any() else D.min()        # bruit, dither ou fond de la coupure
    seuil = min(max(plancher+10, D.max()-95), D.max()-20)
    ok = np.flatnonzero(D > seuil)
    return min(f[ok[-1]], sr*.47) if len(ok) else sr*.47

def matiere(x, sr, r, N, f0, rng, L=.016, pas=.004, gigue=.018, essais=5):
    """Grains reels de l'original, a leur hauteur d'origine, poses au moment correspondant du son ralenti.
    Parmi quelques voisins, on garde celui qui contient le plus d'aigu."""
    h = sosfiltfilt(butter(4, f0, 'highpass', fs=sr, output='sos'), x)
    n = int(L*sr)//2*2; w = np.hanning(n); c = np.r_[0, np.cumsum(h**2)]
    out = np.zeros(N+2*n); p = int(pas*sr)
    for t in range(0, N, p):
        q = (t/r+rng.uniform(-gigue, gigue, essais)*sr-n/2).astype(int)
        q = np.clip(q, 0, max(0, len(x)-n))
        s = q[np.argmax(c[np.minimum(q+n, len(x))]-c[q])]
        g = h[s:s+n]
        out[t:t+len(g)] += g*w[:len(g)]
    return out[n//2:n//2+N]

def corps(y, sr, trou, haut):
    """Aigu tire du son DESCENDU lui-meme (principe SBR) : sa derniere bande encore presente,
    recopiee plus haut par decalages de frequence successifs. Il herite des attaques et du
    mouvement fin du corps. Decalage fait dans le domaine FFT : aucun repliement."""
    a, b = trou*.5, trou*.95; w = b-a
    src = bande(y, a, b, sr)
    n = len(src); X = np.fft.rfft(src); out = np.zeros(n)
    k = 1
    while a+k*w < min(haut, sr*.48):
        d = int(round(k*w*n/sr)); Y = np.zeros_like(X); Y[d:] = X[:len(X)-d]
        out += np.fft.irfft(Y, n); k += 1
    return out

def reconstruit(x, sr, demi_tons, eclat, graine=0, infos=None, matiere_='corps'):
    r = 2**(-demi_tons/12); y = descend(x, r); N = len(y)
    haut = plafond(x, sr); trou = haut/r                    # fin du contenu apres descente
    f0 = max(800., trou)                                    # on ne reconstruit qu'au-dessus du vrai contenu
    nb = max(4, int(round((erb(haut)-erb(f0))/.9))); bd = ierb(np.linspace(erb(f0), erb(haut), nb+1))
    mode = matiere_
    if mode == 'grains':
        M = matiere(x, sr, r, N, f0*.8, np.random.default_rng(graine))
    else:
        Mc = corps(y, sr, trou, haut)
        if mode == 'corps': M = Mc
        else:   # melange : texture de l'original + coherence du corps
            Mg = matiere(x, sr, r, N, f0*.8, np.random.default_rng(graine)); beta = .5
            hp = lambda z: np.sqrt((bande(z, trou, min(haut, sr*.47), sr)**2).mean())+1e-12
            M = Mc/hp(Mc) + beta*Mg/hp(Mg)
    T = int(np.ceil(N/sr/HOP))
    # pente naturelle du son descendu, instant par instant
    bp = ierb(np.linspace(erb(trou/5), erb(trou*.85), 8)); fp = np.log2(np.sqrt(bp[1:]*bp[:-1]))
    P = np.array([10*np.log10(energie(bande(y, a, b, sr), sr, HOP, .03)[:T]/(b-a)) for a, b in zip(bp[:-1], bp[1:])])
    u = fp-fp.mean(); pi_ = (u[:, None]*(P-P.mean(0))).sum(0)/(u**2).sum(); w_ = 10**(P.max(0)/10)*(P.max(0) > P.max()-40); pente = np.clip((pi_*w_).sum()/w_.sum(), -45, 0)          # jamais une pente qui monte
    # mouvement fin du gros objet : celui de sa derniere octave encore presente
    yo = energie(bande(y, trou*.45, trou*.9, sr), sr, HOP, .006)[:T]; fy = 10*np.log10(yo/lisse(yo, int(.03/HOP)))
    a = eclat/100; H = np.zeros(N); tt = np.arange(N); ti = np.arange(T)*HOP*sr
    for lo, hi in zip(bd[:-1], bd[1:]):
        fc = np.log2(np.sqrt(lo*hi))
        nat = P[-1]+pente*(fc-fp[-1])                       # densite (dB/Hz) : prolongement du gros objet
        o = energie(bande(x, lo, hi, sr), sr, HOP/r, .003)  # meme bande dans l'original, etiree avec le son
        o = np.interp(np.arange(T), np.arange(len(o)), o)
        # mouvement fin : celui de l'aigu original, ramene au niveau voulu
        lent = lisse(o, int(.03/HOP)); fin = 10*np.log10(o/lent)
        ori = 10*np.log10(lent/(hi-lo))
        chute = -12*max(0., fc-np.log2(2*trou))                 # au-dela d'une octave au-dessus du trou : -12 dB/oct
        cible = 10**(((1-a)*nat+a*ori+(1-a)*fy+a*fin+chute)/10)*(hi-lo)
        deja = energie(bande(y, lo, hi, sr), sr, HOP, .006)[:T]
        manque = np.maximum(cible-deja, 0)
        mb = bande(M, lo, hi, sr); e = energie(mb, sr, HOP, .006)[:T]
        g = np.sqrt(manque/(e+1e-7*e.max()))
        b = mb*np.interp(tt, ti, g); 
        c = np.sqrt(manque/(energie(b, sr, HOP, .006)[:T]+1e-3*manque.max()+1e-14))  # une correction
        H += b*np.interp(tt, ti, np.clip(c, .5, 2))
    if infos is not None: infos.update(plafond=haut, trou=trou, bandes=nb)
    return y, H

def _canal(job):
    c, sr, st, ec, gr, mt = job; i = {}
    y, H = reconstruit(c, sr, st, ec, gr, i, mt); return y, H, i

def _ecrit(chemin, Y, sr, sous_type):
    tmp = chemin+'.part.wav'; sf.write(tmp, Y, sr, subtype=sous_type); os.replace(tmp, chemin)

def principal():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('entree'); p.add_argument('sortie')
    p.add_argument('--demi-tons', type=float, default=-12); p.add_argument('--eclat', type=float, default=40)
    p.add_argument('--graine', type=int, default=0, help='autre graine = autre variation')
    p.add_argument('--debut', type=float, default=0., help="debut de l'extrait dans le fichier (s)")
    p.add_argument('--duree', type=float, default=0., help="duree de l'extrait (s) ; 0 = jusqu'a la fin")
    p.add_argument('--etat', help='fichier d etat (encours / ok / erreur) pour Reaper')
    p.add_argument('--matiere', choices=['corps', 'grains', 'melange'], default='corps',
                   help="d'ou vient l'aigu : corps = son descendu (defaut), grains = original, melange")
    p.add_argument('--couches', action='store_true', help='ecrit aussi le son descendu et l aigu seul (float 32 bits)')
    a = p.parse_args()
    if a.demi_tons >= 0: p.error('--demi-tons doit etre negatif')
    if not 0 <= a.eclat <= 100: p.error('--eclat doit etre entre 0 et 100')
    info = sf.info(a.entree); sr = info.samplerate
    d = int(round(a.debut*sr)); n = int(round(a.duree*sr)) if a.duree > 0 else -1
    X, sr = sf.read(a.entree, start=d, frames=n, always_2d=True)
    if len(X) < sr*.05: raise ValueError('extrait trop court (moins de 50 ms)')
    _etat(f'encours\ncalcul de {X.shape[1]} canal(aux)')
    jobs = [(c, sr, a.demi_tons, a.eclat, a.graine, a.matiere) for c in X.T]
    if len(jobs) > 1:
        from concurrent.futures import ProcessPoolExecutor        # canaux en parallele : meme calcul
        with ProcessPoolExecutor(min(len(jobs), os.cpu_count() or 1)) as p: res = list(p.map(_canal, jobs))
    else:
        res = [_canal(jobs[0])]
    Yd = np.array([y for y, H, i in res]).T; Ya = np.array([H for y, H, i in res]).T; i = res[-1][2]
    Y = Yd+Ya; pk = np.abs(Y).max(); g = .98/pk if pk > .98 else 1.
    _ecrit(a.sortie, Y*g, sr, 'PCM_24')
    if a.couches:
        base = a.sortie[:-4] if a.sortie.lower().endswith('.wav') else a.sortie
        _ecrit(base+'_descendu.wav', Yd*g, sr, 'FLOAT'); _ecrit(base+'_aigu.wav', Ya*g, sr, 'FLOAT')
    msg = (f"contenu original jusqu'a {i['plafond']:.0f} Hz ; apres descente {i['trou']:.0f} Hz ; "
           f"reconstruit sur {i['bandes']} bandes")
    print(msg); _etat('ok\n'+msg)

if __name__ == '__main__':
    try: principal()
    except SystemExit as e:
        if e.code not in (0, None): _etat('erreur\nArguments refuses (voir la console)')
        raise
    except Exception:
        _etat('erreur\n'+traceback.format_exc()); raise
