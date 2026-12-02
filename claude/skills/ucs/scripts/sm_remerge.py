"""Build a Soundminer 'Remerge Text' file keyed by RecID.

Usage: python sm_remerge.py <soundminer_export.txt> <library_root> <data.csv>

- soundminer_export.txt: Database > Export Results to Text (tab separated, with RecID, Duration
  and SampleRate columns).
- data.csv: comma CSV (UTF-8) with a FilePath column and any of the FIELDS columns below.

Each RecID is matched to a WAV by duration (+-1.5 ms) and sample rate. Identical duplicates are
ambiguous: the first candidate listed in data.csv is used. Output: <library_root>/_SM_remerge.txt
(tab, UTF-8, CRLF). Empty Library/Microphone/RecMedium keep the database value.
"""
import csv
import os
import sys

from ucs_common import wav_info, wavs

FIELDS = ["CatID", "Category", "SubCategory", "CategoryFull", "UserCategory", "FXName", "CreatorID",
          "SourceID", "Description", "Keywords", "Designer", "Library", "Microphone", "RecMedium",
          "Location"]
KEEP_DB = ("Library", "Microphone", "RecMedium")


def norm(p):
    return os.path.normcase(os.path.normpath(p))


def secs(d):
    m, s = d.split(":")[-2:]
    return int(m) * 60 + float(s)


export, root, data = sys.argv[1:4]
with open(data, encoding="utf-8-sig") as f:
    src = {norm(r["FilePath"]): r for r in csv.DictReader(f)}
files = []
for dp, f in wavs(root):
    p = os.path.join(dp, f)
    i = wav_info(p)
    if i and "duration" in i:
        files.append((norm(p), i["duration"], i["rate"]))

with open(export, encoding="latin-1") as f:
    rows = list(csv.DictReader(f, delimiter="\t"))
out, ambiguous, missing = [["RecID"] + FIELDS], 0, []
for e in rows:
    d, sr = secs(e["Duration"]), int(e["SampleRate"])
    cands = [p for p, du, r in files if r == sr and abs(du - d) < 0.0015 and p in src]
    if not cands:
        missing.append(e["RecID"])
        continue
    ambiguous += len(cands) > 1
    s = src[cands[0]]
    vals = []
    for c in FIELDS:
        v = s.get(c, "") or (e.get(c, "") if c in KEEP_DB else "")
        vals.append(v.replace("\t", " ").replace("\n", " ").replace("\r", " "))
    out.append([e["RecID"]] + vals)

with open(os.path.join(root, "_SM_remerge.txt"), "w", encoding="utf-8", newline="") as f:
    csv.writer(f, delimiter="\t", lineterminator="\r\n").writerows(out)
print(len(out) - 1, "rows;", ambiguous, "ambiguous (duplicates);", len(missing), "unmatched RecIDs:", missing[:20])
