"""Test ESC-50 : couper l'aigu de l'original, descendre, reconstruire, comparer a la version complete descendue.
Usage : ESC50=/chemin/vers/audio python tests/test_esc50.py
Colonnes par methode : ecart moyen / ecart absolu moyen (dB) / correlation du mouvement, dans la zone manquante.
"""
import sys, os; sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
from eclat import *; import time
from concurrent.futures import ProcessPoolExecutor
# Sons ESC-50 (https://github.com/karolpiczak/ESC-50, dossier audio/), a telecharger dans ce dossier :
E=os.environ.get('ESC50', '/tmp/esc/a/')
if not E.endswith(os.sep): E+=os.sep
FS=['1-51805-G-33','1-51805-D-33','1-51805-A-33','4-107122-A-33','1-20133-A-39','1-46353-A-49','1-18810-A-49','1-17150-A-12','1-17742-A-12','1-17808-B-12','1-50688-A-17','1-67152-A-17','1-50623-A-15','1-103995-A-30']
FS=[f for f in FS if os.path.exists(E+f+'.wav')]
def lp(x,f,sr):
    X=np.fft.rfft(x);F=np.fft.rfftfreq(len(x),1/sr);X*=np.clip((f*1.02-F)/(f*.04),0,1);return np.fft.irfft(X,len(x))
def exciter(y,trou,sr,ref):
    h=sosfiltfilt(butter(3,trou*.4,'highpass',fs=sr,output='sos'),y);s=np.abs(h).max()+1e-9;d=np.tanh(4*h/s)+.5*np.abs(h/s)
    d=sosfiltfilt(butter(4,trou,'highpass',fs=sr,output='sos'),d);return d*ref/(np.sqrt((d**2).mean())+1e-12)
def un(a):
    f,st=a; x,sr=sf.read(E+f+'.wav'); x=x/np.abs(x).max(); r=2**(-st/12); haut=16000/r if st==-12 else 16000/2
    # fichier "ordinaire": coupe a `haut`; verite: tout le contenu, descendu
    if st==-12: cut=8000
    else: cut=5000
    o=lp(x,cut,sr); V=descend(x,r)
    hz=min(16000/r,cut)                       # la verite contient du reel jusqu'a 16k/r
    trou=cut/r; lo=trou*1.08; hi=hz*.95
    if hi<lo*1.2: return f,st,None
    bs=ierb(np.linspace(erb(lo),erb(hi),5)); A=lambda z:np.array([10*np.log10(energie(bande(z,a,b,sr),sr,.01,.02)) for a,b in zip(bs[:-1],bs[1:])])
    va=A(V); mk=va>va.max()-40; R={}
    def note(n,z):
        za=np.maximum(A(z),va.max()-60); d=(za-np.maximum(va,va.max()-60))[mk]; R[n]=(d.mean(),np.abs(d).mean(),np.corrcoef(za[mk],va[mk])[0,1])
    y=descend(o,r); note('rien',y)
    vr=np.sqrt((bande(V,lo,hi,sr)**2).mean()); note('exciter*',y+exciter(y,trou,sr,vr))
    for e in(0,15,30,50,100):
        yy,H=reconstruit(o,sr,st,e); note(f'eclat {e}',yy+H)
    return f,st,R
if __name__=='__main__':
    t=time.time(); jobs=[(f,s) for s in(-12,-24) for f in FS]
    with ProcessPoolExecutor(2) as p: Z=list(p.map(un,jobs))
    for s in(-12,-24):
        print('==',s)
        for f,st,R in Z:
            if st==s and R: print(f,'  '.join(f'{k}:{v[0]:+.0f}/{v[1]:.0f}/{v[2]:.2f}' for k,v in R.items()))
        G=[R for f,st,R in Z if st==s and R]
        if G:
            for k in G[0]: print('  mediane',k,np.round(np.median([g[k] for g in G],0),2))
    print(round(time.time()-t),'s')
