"""Shared helpers: UCS list and minimal WAV chunk reading (stdlib only)."""
import csv
import os
import re
import struct

HERE = os.path.dirname(os.path.abspath(__file__))
TSV = os.path.join(HERE, "..", "UCS_v8.2.1_CatIDs.tsv")


def load_ucs():
    """CatID -> (Category, SubCategory)."""
    with open(TSV, encoding="utf-8") as f:
        return {r[0]: (r[1], r[2]) for r in csv.reader(f, delimiter="\t") if len(r) >= 3}


def catid_of(filename):
    return filename.split("_")[0].split("-")[0]


def wav_info(path):
    """Return dict(duration, rate, channels, bits, ixml) or None if not a WAV."""
    out = {"ixml": ""}
    with open(path, "rb") as f:
        if f.read(12)[:4] not in (b"RIFF", b"RF64"):
            return None
        while True:
            h = f.read(8)
            if len(h) < 8:
                break
            cid, size = h[:4], struct.unpack("<I", h[4:])[0]
            if cid == b"fmt ":
                b = f.read(size)
                out["channels"], out["rate"] = struct.unpack("<HI", b[2:8])
                out["bits"] = struct.unpack("<H", b[14:16])[0]
                f.seek(size & 1, 1)
            elif cid == b"iXML":
                out["ixml"] = f.read(size).decode("utf-8", "ignore")
                f.seek(size & 1, 1)
            else:
                if cid == b"data":
                    out["data"] = size
                f.seek(size + (size & 1), 1)
    if "data" in out and "rate" in out:
        out["duration"] = out["data"] / (out["channels"] * out["bits"] // 8) / out["rate"]
    return out


def ixml_field(ixml, tag):
    m = re.search(r"<%s>(.*?)</%s>" % (tag, tag), ixml, re.S)
    return m.group(1).strip().replace("&amp;", "&") if m else ""


def wavs(root):
    for dp, _, fs in os.walk(root):
        for f in fs:
            if f.lower().endswith(".wav"):
                yield dp, f
