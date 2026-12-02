# sound-tools

Tools for recording, naming and tagging sounds with the **Universal Category System (UCS)**, using REAPER and Soundminer.

## Contents

| Folder | File | Purpose |
|---|---|---|
| `reaper/` | `UCS_CSV_to_Regions_and_Render.lua` | Reads a UCS CSV, renames REAPER regions and renders each region to WAV with its own metadata (iXML USER, BWF, INFO). |
| `reaper/` | `UCS_Setup_Render_Metadata_Wildcards.lua` | Sets the project render metadata (iXML USER, BWF, INFO) to `$region(Tag)[;]` wildcards, so a normal render writes each region's own UCS metadata. |
| `ucs/` | `UCS_Tagging_Template.csv` | CSV template to fill in (`;` separator). |
| `ucs/` | `UCS_v8.2.1_Full_List.csv` | Official UCS v8.2.1 list (CatID reference). |

## Installation in REAPER (ReaPack)

1. In REAPER: **Extensions > ReaPack > Import repositories…**
2. Paste this URL:
   ```
   https://github.com/Jannots1/sound-tools/raw/main/index.xml
   ```
3. **Extensions > ReaPack > Browse packages**, search for "UCS", install.

Manual installation: **Actions > Show action list > New action > Load ReaScript…** and pick the `.lua` file.

## Workflow

1. Record, import and edit in REAPER; create one region per sound.
2. Fill in the UCS CSV (one row per region, in timeline order).
3. Run the script: it renames the regions, then either renders the WAV files with their metadata right away, or adds one job per region to the render queue (**File > Render queue > Render all**). Always re-export through the script: a plain File > Render does not carry the per-region metadata.
4. Import into Soundminer, check the field mapping, then **Embed**.

## Credits

The UCS list belongs to the [Universal Category System](https://universalcategorysystem.com) project (Tim Nielsen, Justin Drury, Kai Paquin and contributors) and is freely distributed. It is included here for reference.
