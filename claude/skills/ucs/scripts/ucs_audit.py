"""Audit UCS compliance of every WAV under a folder.

Usage: python ucs_audit.py <folder>
Writes <folder>/_UCS_audit.csv (File;Issues) and prints a summary. Changes nothing.
"""
import csv
import os
import re
import sys
from collections import Counter

from ucs_common import catid_of, ixml_field, load_ucs, wav_info, wavs

SOURCE_IDS = {"NONE", "CUSTOM", "FIELDRECORDING", "FOLEY", "CONTACTMIC"}

root = sys.argv[1]
ucs = load_ucs()
issues, creators, sources, rows = Counter(), Counter(), Counter(), []
for dp, f in wavs(root):
    rel = os.path.relpath(os.path.join(dp, f), root)
    parts = f[:-4].split("_")
    p = []
    cid = catid_of(f)
    if cid not in ucs:
        p.append("bad CatID")
    elif os.path.dirname(rel).upper() != os.path.join(*ucs[cid]).upper():
        p.append("wrong folder")
    if len(parts) < 3:
        p.append("missing CreatorID")
    elif len(parts) > 4:
        p.append("too many _ parts")
    fx = parts[1] if len(parts) > 1 else ""
    if fx and " " not in fx and len(fx) > 12:
        p.append("FXName run-together")
    if re.search(r"-\d{3}$", f[:-4]):
        p.append("-00x render suffix")
    if len(parts) > 2:
        creators[parts[2]] += 1
        if parts[2] != "SJANNOT":
            p.append("CreatorID not SJANNOT")
    if len(parts) > 3:
        sources[parts[3]] += 1
    info = wav_info(os.path.join(dp, f))
    if info is None:
        p.append("unreadable")
    elif "CATID" not in info["ixml"].upper():
        p.append("no UCS iXML metadata")
    elif "zTAKE" in ixml_field(info["ixml"], "DESCRIPTION") + ixml_field(info["ixml"], "KEYWORDS"):
        p.append("Zoom zTAKE junk in Description/Keywords")
    if len(parts) > 3 and parts[3] not in SOURCE_IDS:
        p.append("SourceID not standard")
    for x in p:
        issues[x] += 1
    rows.append((rel, "; ".join(p)))

with open(os.path.join(root, "_UCS_audit.csv"), "w", encoding="utf-8-sig", newline="") as o:
    w = csv.writer(o, delimiter=";")
    w.writerow(["File", "Issues"])
    w.writerows(rows)
print(len(rows), "files")
for k, v in issues.most_common():
    print("  %4d  %s" % (v, k))
print("CreatorIDs:", dict(creators))
print("SourceIDs:", dict(sources))
