"""Compare the municipality quadtree with the Statistics Bureau list
"市区町村別メッシュ・コード一覧" (municipality -> 3rd meshes, 2020-10-01).

For every (municipality, mesh) pair in the list, the quadtree leaves of that
mesh should contain the municipality. Differences are expected where the
municipalities changed after 2020-10-01 (Hamamatsu wards, 2024-01-01) and
where a municipality only touches a mesh by a sliver smaller than one cell.
Standard library only. Writes <out>/tests/crosscheck_mesh.txt.
"""
import argparse
import collections
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
_W = __import__("pathlib").Path(__file__).resolve().parents[2] / "work" / "geodata"   # the sources you downloaded, and the tables
from lookup import QuadTreeFile, NODE_FLAG  # noqa: E402


def leaves(qt, v, acc):
    if v & NODE_FLAG:
        n = v & ~NODE_FLAG
        ch = struct.unpack("<4I", qt.read(qt.h["auxoff"] + 16 * n, 16))
        for c in ch:
            leaves(qt, c, acc)
    elif v:
        acc.add(v)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--src", default=str(_W / "src"))
    ap.add_argument("--out", default=str(_W))
    args = ap.parse_args()
    qt = QuadTreeFile(os.path.join(args.out, "tables", "muniqt.bin"))
    h = qt.h
    raw = qt.read(h["recoff"], 8 * h["nrec"])
    table = {}
    for i in range(h["nrec"]):
        c, v = struct.unpack_from("<II", raw, 8 * i)
        acc = set()
        leaves(qt, v, acc)
        table[c] = acc
    listed = collections.defaultdict(set)
    names = {}
    for i in range(1, 48):
        with open(os.path.join(args.src, "mesh", "%02d.csv" % i), "rb") as f:
            text = f.read().decode("cp932")
        for line in text.splitlines()[1:]:
            parts = line.split(",")
            if len(parts) < 3:
                continue
            code = int(parts[0]); names[code] = parts[1]
            m = parts[2].strip().rstrip("*＊")
            listed[int(m)].add(code)
    missing = collections.Counter()
    extra = collections.Counter()
    nomesh = 0
    pairs = 0
    for m, codes in listed.items():
        have = table.get(m, set())
        if not have:
            nomesh += 1
        for c in codes:
            pairs += 1
            if c not in have:
                missing[c] += 1
    for m, have in table.items():
        for c in have - listed.get(m, set()):
            extra[c] += 1
    out = []
    out.append("list pairs %d, meshes in list %d, of which not in table %d" % (
        pairs, len(listed), nomesh))
    out.append("listed pair not in table: %d pairs" % sum(missing.values()))
    for c, n in missing.most_common(40):
        out.append("  %05d %s: %d meshes" % (c, names.get(c, "?"), n))
    out.append("table pair not in list: %d pairs" % sum(extra.values()))
    for c, n in extra.most_common(40):
        out.append("  %05d %s: %d meshes" % (c, names.get(c, "(not in 2020 list)"), n))
    os.makedirs(os.path.join(args.out, "tests"), exist_ok=True)
    with open(os.path.join(args.out, "tests", "crosscheck_mesh.txt"), "w",
              encoding="utf-8") as f:
        f.write("\n".join(out) + "\n")
    sys.stdout.reconfigure(encoding="utf-8")
    print("\n".join(out))


if __name__ == "__main__":
    main()
