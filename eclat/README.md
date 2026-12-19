# Éclat

Outil hors ligne pour sound designer. Quand on descend un son en varispeed, l'aigu se vide.
Éclat analyse l'original et reconstruit l'aigu manquant, en restant calé sur le mouvement du son.

Fin du contenu d'un fichier à 48 kHz après descente : 12 kHz à −12 demi-tons, 6 kHz à −24.

**Limite de fond :** les vrais ultrasons n'ont jamais été enregistrés dans un fichier à 48 kHz.
Le résultat est une estimation plausible, pas une restauration exacte.

## Principe
1. Descendre le son (varispeed).
2. Mesurer, bande par bande (bandes ERB), le niveau et le mouvement de l'aigu, étirés dans le temps.
3. Remplir le trou **au-dessus de la fin du vrai contenu seulement**, avec l'aigu tiré du son
   descendu lui-même : sa dernière bande encore présente, recopiée plus haut (principe SBR des
   codecs). L'aigu garde ainsi les attaques et les craquements du corps. Son niveau suit la cible
   bande par bande. Rien n'est synthétisé. (`--matiere grains` : ancienne méthode, grains de l'original.)
4. Réglage `eclat` : 0 = prolonge la pente du son descendu (gros objet, « naturel ») ;
   100 = garde la brillance de l'original (« référence »).

## Utilisation
- Dans REAPER : `reaper/Eclat_Reconstruct_highs_after_pitch_down.lua` (voir plus bas).
- En ligne de commande :
  `python eclat.py entree.wav sortie.wav --demi-tons -24 --eclat 30 [--graine 0] [--debut 1.5 --duree 3]`
- Dépendances : Python 3, `numpy`, `scipy`, `soundfile` (`python3 -m pip install numpy scipy soundfile`).
- Mono et stéréo (chaque canal est traité à part, en parallèle). Le fichier d'origine n'est jamais modifié.
- `--couches` : écrit aussi `sortie_descendu.wav` et `sortie_aigu.wav`.
- **Règle : la qualité prime sur la vitesse.** Une optimisation n'est gardée que si la sortie reste
  identique. Déc. 2026 : lissage par FFT et canaux en parallèle, sortie identique bit pour bit,
  10 s de stéréo à −24 en 7 s au lieu de 19 s. Un calcul des enveloppes par blocs (encore 2× plus
  rapide) a été écarté : il modifiait l'aigu ajouté (écart à −27…−30 dB).

### Script REAPER (version 0.4)
Sélectionner un ou plusieurs items audio, lancer l'action. Une boîte demande les demi-tons,
le réglage Éclat et la variation. Le calcul tourne en arrière-plan (petite fenêtre de suivi, REAPER
reste utilisable). Le rendu arrive sur une nouvelle piste « Éclat » sous la piste d'origine, à la même position.
**Couches séparées** (oui par défaut) : deux pistes, le son descendu et l'aigu reconstruit seul
(float 32 bits). Faders à 0 dB, leur somme est exactement le rendu (vérifié : écart d'un pas
d'arrondi 24 bits). Le fader de l'aigu règle la quantité d'aigu sans recalcul. Changer les demi-tons
ou le réglage Éclat demande en revanche un nouveau calcul.
Le premier lancement cherche un Python qui a numpy/scipy/soundfile (Homebrew, /usr/local, /usr/bin
sur Mac ; `py`/`python` sous Windows) ; sinon il demande le chemin. Répondre `o` à « Changer de
Python ? » pour le redemander. Le script cherche `eclat.py` à côté de lui, puis dans `../eclat/`.
Pas encore pris en compte : vitesse de lecture de la take, volume, fondus et FX de l'item ;
les sources en section ou inversées (faire « Glue » avant).

## Historique des validations

### v1 (première version)
Test ESC-50 (14 sons, aigu coupé puis comparé à la version complète descendue) : écart moyen de
8,7 dB à −12 et 8,0 dB à −24 (Éclat 50), contre 10,9 / 10,5 dB pour un exciter avantagé.
Bois trop brillant de 10 à 17 dB. L'élargissement des limites de pente (en cours à l'époque)
n'a rien changé de mesurable.

### Test avec vraie référence : CO-100K (déc. 2026)
Enregistrement 96 kHz « Squishing Soaked Cornflakes » (micro CO-100K) : de vrais ultrasons jusqu'à
40 kHz, 33 dB au-dessus du bruit. Entrée = extrait ramené à 48 kHz ; référence = 96 kHz descendu.
- La v1 était juste en médiane dans la zone vérifiable, mais **à 0, environ +30 dB d'aigu au-dessus
  de 12 kHz** (pente montante prolongée sur 2 octaves) et +6 dB sur les moments forts.
  À l'écoute : **agressif, saturation désagréable**. La médiane en dB cachait ce défaut.
- Sur ce son, le réglage 100 est plus sombre que la vérité : ses ultrasons sont plus brillants que son
  aigu audible. « Brillance de l'original » ne veut donc pas toujours dire « plus brillant ».

### v2
1. Une seule pente pour tout le son (mesurée instant par instant, elle bruitait le mouvement).
2. La pente prolongée ne monte jamais (au plus plate).
3. Au-delà d'une octave au-dessus de la fin du contenu, l'aigu ajouté décroît de 12 dB/octave
   (choix prudent : non vérifiable sans enregistrement 192 kHz).

| | CO-100K −24, Éclat 0 : énergie 6–9 / 9–12 kHz | loudness | ESC-50, écart Éclat 50 à −12 / −24 |
|---|---|---|---|
| v1 | +6,5 / +5,8 dB | +8,4 LU | 8,7 / 8,2 dB |
| v2 | +3,1 / +0,2 dB | +1,7 LU | 8,6 / 7,5 dB |

À −12 sur CO-100K, v2 à 30–50 : énergie à ±0,5 dB de la vérité, loudness quasi identique.
**Écoute : v2 nettement mieux que v1.**
Reste : le mouvement suit moins bien qu'un exciter (corrélation 0,68 contre 0,69 à −24 et 0,77 à −12) ;
bois encore trop brillant sur ESC-50 à −12.

### v3 (actuelle, déc. 2026)
Écoute de la v2 contre la vraie référence 96k : « noisy, fuzzy, crunchy, comme un bit crusher » et
« aigu qui ne colle pas au son, comme posé à côté ». Causes trouvées et corrigées :
1. **Matière** : les grains de l'original (16 ms, superposés) rendaient denses et bruités des
   craquements nets. Mesure de netteté (kurtosis, cornflakes secs) : vérité 16 / 27 (−24 / −12),
   v2 12,8 / 17,0, **v3 17,3 / 29,1**. L'aigu est maintenant tiré du son descendu (SBR).
2. **Chevauchement** : la reconstruction commençait à 60 % de la fin du contenu et ajoutait de
   l'artificiel par-dessus du vrai son déjà complet (+2 à +6 dB). Elle commence maintenant
   exactement à la fin du vrai contenu.
3. **Détection** de cette fin : plafonnée à 20 kHz avant ; maintenant cherchée au-dessus du
   plancher (bruit, dither, coupure), jusqu'à 0,47 × la fréquence d'échantillonnage.

| Éclat 30 | suit le vrai mouvement −24 / −12 | écart moyen −24 / −12 |
|---|---|---|
| CO-100K humide, v2 | 0,42 / 0,46 | 8,9 / 8,3 dB |
| CO-100K humide, v3 | 0,60 / 0,64 | 7,9 / 7,0 dB |
| CO-100K secs, v2 | 0,63 / 0,65 | 6,9 / 6,9 dB |
| CO-100K secs, v3 | 0,78 / 0,82 | 5,8 / 5,3 dB |

ESC-50 : aucune régression (Éclat 30 : 8,1 / 7,7 dB contre 8,5 / 7,8). Impact de pierre 192 kHz :
au-delà de ~30 kHz l'original ne contient que du bruit de micro, référence fiable seulement
jusqu'à ~7,5 kHz à −24.
Reste : Éclat 30 encore un peu trop brillant (+3 à +6 dB) sur ces sons ; risque d'aigu métallique
sur les sons à hauteur définie (la recopie ne respecte pas les rapports harmoniques ; variante
possible : transposition à l'octave).

## Tests
- `tests/test_esc50.py` : `ESC50=/chemin/vers/ESC-50/audio python tests/test_esc50.py`
  (14 sons du dépôt https://github.com/karolpiczak/ESC-50).
- `tests/test_co100k.py son_96k.wav [debut_s ...]` : test avec vraie référence ; mesure aussi
  l'énergie par bande et la loudness (`pyloudnorm`, facultatif). Les fichiers audio ne sont pas dans le dépôt.

## Prochaines étapes
1. Essayer le script REAPER sur un vrai projet (Mac) et remonter la console en cas d'erreur.
2. Écouter la v3 sur des sons à hauteur définie (voix, objets résonants) ; si métallique,
   essayer la transposition harmonique.
3. Revoir le réglage par défaut (Éclat 30 un peu trop brillant sur les sons testés).
4. Vérifier au-dessus de 12 kHz avec un enregistrement 192 kHz.
5. Comparer à AudioSR (licence MIT).
6. Plus tard : mode restauration sans référence (sons ternes), même moteur.
