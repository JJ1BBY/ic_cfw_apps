# SPDX-License-Identifier: MIT
"""IAU MDC established showers + NASA MEO Report 13 -> data/meteor/showers.csv.

    python -m tools.meteor.build_csv streamestablisheddata2026.txt \
        data/meteor/meo13_table3.csv data/meteor/showers.csv

streamestablisheddata*.txt: the IAU Meteor Data Center's list of established
showers (https://ta3.sk/IAUC22DB/MDC2022, Downloads, "Established Showers";
each person downloads it; cite Jenniskens et al. 2020, PSS 182, 104821).
It has several rows (parameter sets from different papers) per shower.

One row per shower:
- the parameter set: Brown et al. 2010, else Brown et al. 2008 (the CMOR radar
  surveys, the same radar as Report 13), else the newest paper; a value the
  chosen row leaves empty is taken from the next row in that order (its
  source is written in the "source" column).
- peak: Report 13's lambda_pk when the shower is in it, else the row's LoS.
- strength: Report 13's peak flux (CMOR, km^-2 hr^-1) when the shower is in
  it, else empty (unknown). zhr_equiv = flux x ZHR_PER_FLUX (below), the same
  scale for night and daytime showers.
- profile: Report 13's (kind, lambda0, a, b, c) when there, else a symmetric Laplace
  profile that falls to e^-3 at the edges of the activity period.
- daytime: "Daytime" in the name. south: declination below -30 degrees (the
  CMOR radar is at 43 N; such showers are weak or missing in its data)."""
from __future__ import annotations

import csv
import math
import re
import statistics
import sys
from pathlib import Path

# ZHR per unit of CMOR peak flux: the median, over the showers that are both in
# Report 13 and in NASA MEO's 2025 forecast table 3 (a work of the US Government,
# public use permitted; https://ntrs.nasa.gov/citations/20240012381), of
# forecast ZHR / Report 13 flux. The October Draconids (an outburst) and the
# Andromedids (not in Report 13) are left out. The ratio spreads widely (from
# 150 for SDA to 5700 for PER: visual ZHR counts bigger meteoroids than the
# radar), so zhr_equiv is a radio-scale figure, not the visual ZHR.
FORECAST_2025_ZHR = {"QUA": 65, "ETA": 75, "ZPE": 20, "ARI": 49, "SDA": 20, "CAP": 3,
                     "PER": 92, "DSX": 15, "GEM": 90, "URS": 9}

COLUMNS = ["iau", "code", "name", "daytime", "south", "lambda_begin", "lambda_peak",
           "lambda_end", "lambda0", "ra", "dec", "dra", "ddec", "vg", "flux_pk", "zhr_equiv",
           "profile", "a", "b", "c", "source"]

PREF = ("Brown et al., 2010", "Brown et al., 2008")


def read_mdc(path: Path) -> list[dict]:
    rows = []
    for line in path.read_text(encoding="latin-1").splitlines():
        if not line.startswith('"'):
            continue
        f = [x.strip().strip('"').strip() for x in line.split("|")]
        if not f[1].isdigit() or not f[3]:
            print(f"MDC LP {f[0]} ({f[6]}): no IAU number or code yet, left out")
            continue
        ref = re.sub(r"<[^>]*>", "", f[35])
        ref = re.sub(r"^\d+[\]\)]\s*", "", ref).strip().rstrip(".")
        year = re.search(r"(19|20)\d\d", ref)
        rows.append(dict(lp=int(f[0]), iau=int(f[1]), code=f[3], status=f[4], name=f[6],
                         activity=f[7], LoSb=f[8], LoSe=f[9], LoS=f[10], Ra=f[11], De=f[12],
                         dRa=f[13], dDe=f[14], Vg=f[15], ref=ref,
                         year=int(year.group(0)) if year else 0))
    return rows


def read_meo(path: Path) -> dict[str, dict]:
    lines = [l for l in path.read_text(encoding="utf-8").splitlines() if not l.startswith("#")]
    return {r["code"]: r for r in csv.DictReader(lines)}


def _num(s: str) -> float | None:
    s = s.strip().strip("[]").strip()
    try:
        v = float(s)
    except ValueError:
        return None
    return v if math.isfinite(v) else None  # the file has "nan" in places


def order(sets: list[dict]) -> list[dict]:
    def key(r):
        p = PREF.index(r["ref"]) if r["ref"] in PREF else len(PREF)
        return (p, -r["year"], r["lp"])
    return sorted(sets, key=key)


def pick(sets: list[dict], field: str) -> tuple[float | None, dict | None]:
    for r in order(sets):
        v = _num(r[field])
        if v is not None:
            return v, r
    return None, None


def zhr_per_flux(meo: dict[str, dict]) -> float:
    return statistics.median(z / float(meo[c]["flux_pk"])
                             for c, z in FORECAST_2025_ZHR.items() if c in meo)


def build(mdc_rows: list[dict], meo: dict[str, dict]) -> tuple[list[dict], list[str]]:
    k_zhr = zhr_per_flux(meo)
    by = {}
    for r in mdc_rows:
        by.setdefault((r["iau"], r["code"]), []).append(r)
    out, notes = [], []
    for (iau, code), sets in by.items():
        main = order(sets)[0]
        src = {}
        vals = {}
        for field in ("LoSb", "LoSe", "LoS", "Ra", "De", "dRa", "dDe", "Vg"):
            v, r = pick(sets, field)
            vals[field] = v
            if r is not None:
                src[field] = r
        if vals["LoS"] is None or vals["Ra"] is None or vals["De"] is None:
            notes.append(f"{code}: no peak or radiant, left out")
            continue
        m = meo.get(code)
        peak = float(m["lambda_pk"]) if m else vals["LoS"]
        lb, le = vals["LoSb"], vals["LoSe"]
        if lb is not None and le is not None:
            before = (peak - lb) % 360.0
            after = (le - peak) % 360.0
            if before > 180.0 or after > 180.0:  # the peak outside the period
                notes.append(f"{code}: peak {peak} outside {lb}..{le}; period kept around the peak")
                half = ((le - lb) % 360.0) / 2.0
                before = after = half
        else:
            before = after = None
        if m:
            k, l = float(m["k"]), float(m["l"])
            prof, a, b, c = m["fit"][0], k * (1 - l), k * (1 + l), float(m["c"])
            lam0 = float(m["lambda0"])
        else:
            half = max(1.0, (before + after) / 2.0) if before is not None else None
            kk = 3.0 / half if half else 0.5
            prof, a, b, c = "D", kk, kk, 0.0
            lam0 = peak
        if before is None:
            # no period in any row: where the profile falls to 5 %
            before = 3.0 / a if a > 0 else 5.0
            after = 3.0 / b if b > 0 else 5.0
            notes.append(f"{code}: no activity period, made from the profile")
        drift_note = ""
        if vals["dRa"] is None or vals["dDe"] is None:
            notes.append(f"{code}: no radiant drift in any row (0 used)")
            drift_note = "; no drift"
        refs = sorted({f"LP{r['lp']} {r['ref']}" for r in src.values()},
                      key=lambda s: (s != f"LP{main['lp']} {main['ref']}", s))
        source = "MDC " + " + ".join(refs) + drift_note
        if m:
            source += "; MEO Report 13"
        out.append(dict(
            iau=iau, code=code, name=main["name"], daytime=int("daytime" in main["name"].lower()),
            south=int(vals["De"] < -30.0),
            lambda_begin=round((peak - before) % 360.0, 2), lambda_peak=round(peak % 360.0, 3),
            lambda_end=round((peak + after) % 360.0, 2), lambda0=round(lam0 % 360.0, 4), ra=vals["Ra"], dec=vals["De"],
            dra=vals["dRa"] if vals["dRa"] is not None else 0.0,
            ddec=vals["dDe"] if vals["dDe"] is not None else 0.0,
            vg=vals["Vg"] if vals["Vg"] is not None else 0.0,
            flux_pk=m["flux_pk"] if m else "", zhr_equiv=round(float(m["flux_pk"]) * k_zhr) if m else "",
            profile=prof, a=round(a, 4), b=round(b, 4), c=round(c, 3), source=source))
    for c in sorted(set(meo) - {r["code"] for r in out}):
        notes.append(f"{c}: in Report 13 but not an established MDC shower (left out)")
    out.sort(key=lambda r: r["lambda_peak"])
    return out, notes


def main(argv: list[str]) -> int:
    mdc_rows = read_mdc(Path(argv[1]))
    meo = read_meo(Path(argv[2]))
    rows, notes = build(mdc_rows, meo)
    dst = Path(argv[3])
    with dst.open("w", newline="", encoding="utf-8") as f:
        f.write(f"# Meteor showers for the METEOR module. Made by "
                f"tools/meteor/build_csv.py from {Path(argv[1]).name} (IAU Meteor Data Center, "
                f"Jenniskens et al. 2020, PSS 182, 104821) and NASA MEO Report 13 (Moorhead, "
                f"Campbell-Brown, Brown 2024). zhr_equiv = CMOR peak flux x "
                f"{zhr_per_flux(meo):.0f} (radio scale). Peak dates and outlooks are the "
                f"module's own calculations.\n")
        w = csv.DictWriter(f, COLUMNS)
        w.writeheader()
        w.writerows(rows)
    for n in notes:
        print(n)
    print(f"{len(rows)} showers ({sum(1 for r in rows if r['flux_pk'] != '')} with a strength, "
          f"{sum(r['daytime'] for r in rows)} daytime) -> {dst}; ZHR per flux "
          f"{zhr_per_flux(meo):.0f}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
