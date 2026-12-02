# sound-tools

Outils pour enregistrer, nommer et taguer des sons selon l'**Universal Category System (UCS)**, avec REAPER et Soundminer.

## Contenu

| Dossier | Fichier | Rôle |
|---|---|---|
| `reaper/` | `UCS_CSV_to_Regions_and_Render.lua` | Lit un CSV UCS, renomme les régions REAPER et rend chaque région en WAV avec ses métadonnées (iXML USER, BWF, INFO). |
| `ucs/` | `UCS_Tagging_Template.csv` | Modèle de CSV à remplir (séparateur `;`). |
| `ucs/` | `UCS_v8.2.1_Full_List.csv` | Liste officielle UCS v8.2.1 (référence des CatID). |

## Installation dans REAPER (ReaPack)

1. Dans REAPER : **Extensions > ReaPack > Import repositories…**
2. Colle cette URL :
   ```
   https://github.com/Jannots1/sound-tools/raw/main/index.xml
   ```
3. **Extensions > ReaPack > Browse packages**, cherche « UCS », installe.

Installation manuelle : **Actions > Show action list > New action > Load ReaScript…** et choisis le fichier `.lua`.

## Workflow

1. Enregistrer, importer et éditer dans REAPER, créer une région par son.
2. Remplir le CSV UCS (une ligne par région, dans l'ordre de la timeline).
3. Lancer le script : il renomme les régions puis rend les WAV avec leurs métadonnées.
4. Importer dans Soundminer, vérifier le mapping des champs, puis **Embed**.

## Crédits

La liste UCS est la propriété du projet [Universal Category System](https://universalcategorysystem.com) (Tim Nielsen, Justin Drury, Kai Paquin et contributeurs), distribuée librement. Elle est incluse ici comme référence.
