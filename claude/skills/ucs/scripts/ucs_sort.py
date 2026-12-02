"""Move WAVs into <root>/<Category>/<SubCategory>/ from their CatID prefix.

Usage: python ucs_sort.py <root> [--go]
Dry run unless --go. Handles loose files at the root and directly inside category folders.
Never overwrites; appends moves to <root>/_UCS_sort_log.txt. Unknown CatIDs are listed and left.
"""
import os
import shutil
import sys
from collections import Counter

from ucs_common import catid_of, load_ucs

root, go = sys.argv[1], "--go" in sys.argv
ucs = load_ucs()
dirs = [root] + [os.path.join(root, d) for d in os.listdir(root) if os.path.isdir(os.path.join(root, d))]
moves, left = [], []
for d in dirs:
    for f in os.listdir(d):
        p = os.path.join(d, f)
        if not (os.path.isfile(p) and f.lower().endswith(".wav")):
            continue
        cid = catid_of(f)
        if cid not in ucs:
            left.append(os.path.relpath(p, root))
            continue
        dest = os.path.join(root, *ucs[cid])
        if os.path.exists(os.path.join(dest, f)):
            left.append(os.path.relpath(p, root) + " (target exists)")
            continue
        moves.append((p, dest, f))

print(dict(Counter(os.path.relpath(m[1], root) for m in moves)))
print("Not moved:", left)
if go:
    with open(os.path.join(root, "_UCS_sort_log.txt"), "a", encoding="utf-8") as log:
        for p, dest, f in moves:
            os.makedirs(dest, exist_ok=True)
            shutil.move(p, os.path.join(dest, f))
            log.write(os.path.relpath(os.path.join(dest, f), root) + "\n")
    print(len(moves), "moved")
else:
    print(len(moves), "to move (dry run, add --go)")
