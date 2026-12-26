#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Generate extensions/plugins/pixel_merge/core/ps_lens_db.h (the ps_lens lens table).

Target: Nikon Z 7II pixel-shift DNGs (full frame, crop factor 1, 3:2: 8256 x 5504 at 1x,
16512 x 11008 at 2x).

Inputs
  --lenses  data/lenses.json: lens identity (names, LensID, LensSpecification, constant
            serials, which Lensfun model holds the calibration). Facts, MIT.
  --lensfun Lensfun-format XML files (a full Lensfun db file, an excerpt, or your own
            calibration in the same format, e.g. written by `z7ii-pixelshift lenscal`).
            CC BY-SA 3.0 when taken from Lensfun. Calibration entries of the same <model>
            are merged across files (e.g. Lensfun distortion + your own TCA and vignetting);
            two different entries of the same kind for the same focal length (and, for
            vignetting, aperture and distance) are an error.

The output header is CC BY-SA 3.0 whenever a Lensfun-format coefficient went into it.

Distortion (Lensfun "ptlens"; primes only):
  Lensfun/Hugin: r_d = r_u * (a r_u^3 + b r_u^2 + c r_u + 1 - a - b - c), r = 1 at the
  "Hugin scale" = hypot(36, 24) / cropfactor / hypot(aspect, 1) / 2 mm on the sensor
  (lensfun libs/lensfun/mod-coord.cpp, rescale_polynomial_coefficients), i.e. half the
  short side of the calibration frame.
  DNG WarpRectilinear2 (opcode 14, DNG 1.6): source = centre + (dest - centre) * f(r),
  f = kr0 + kr1 r + ... + kr14 r^14, r = |dest - centre| / distance from the centre to the
  farthest corner (DNG SDK dng_lens_correction.cpp, dng_filter_warp).
  With s = corner radius / Hugin scale (sqrt(13)/2 for a full 3:2 frame at crop 1) and
  F(u) = a u^3 + b u^2 + c u + 1-a-b-c:  kr_k = F_k s^k. The same function, no fit.
  Lensfun itself additionally scales the corrected image by 1/(1-a-b-c) (database.cpp
  real-focal default); a uniform scale changes no line, so it is not reproduced.
  No even-polynomial WarpRectilinear (opcode 1) is written: it cannot follow ptlens (about
  4 px off at the 45 MP corner for the Viltrox 14 mm).

Lateral CA (Lensfun "linear" kr, kb or "poly3" vr, cr, br, vb, cb, bb):
  Lensfun maps the distorted green radius r_d to the red one: r_R = r_d kr (linear) or
  r_R = r_d (br r_d^2 + cr r_d + vr) (poly3, Hugin units; lensfun mod-subpix.cpp), after
  the distortion (modifier.cpp: scaling, geometry, distortion, TCA). So the red plane of
  WarpRectilinear2 is R(u) = F(u) * T_R(u F(u)), a polynomial of degree 11 <= 14: exact.
  Three planes (R, G, B) are written when TCA data exists, one plane otherwise.

Vignetting (Lensfun "pa"): Lensfun C_d = C_s / (1 + k1 r^2 + k2 r^4 + k3 r^6), r = 1 at
  hypot(36, 24) / cropfactor / 2 mm, i.e. the corner of the frame (mod-color.cpp,
  modifier.cpp "for the vignetting model pa, r = 1 is the corner of the image"). DNG
  FixVignetteRadial (opcode 3, DNG 1.3): pixel *= 1 + k0 x + k1 x^2 + k2 x^3 + k3 x^4 +
  k4 x^5, x = r^2, r = 1 at the farthest corner (dng_vignette_radial_function; maxRadius in
  dng_opcode_FixVignetteRadial::Prepare). r_pa = t rho with t = cropfactor_cal / 1 (the
  Z 7II DNG frame is crop 1), exact; t = 1 for a full-frame calibration, the two radii are
  then the same point. The gain 1/V is not a polynomial, so k0..k4 are a minimax fit of
  the relative error |gain x V - 1| on x = rho^2 in [0, 1] (Lawson iteration on 301
  Chebyshev-Lobatto points, error checked on 20001 evenly spaced points). One gain per 1/3-stop f-number from the lens's maximum aperture
  to f/22; the pa terms at each f-number come from Lensfun's own interpolation (lens.cpp
  InterpolateVignetting: inverse distance weighting, power 3.5, over the axes 4/aperture
  and 0.1/distance; no data when the nearest calibration is farther than 1), evaluated at
  distance 1000 (far focus; the DNG does not carry the focus distance).

Only + - * / and sqrt are used, so the bit patterns are the same on every IEEE host.
Usage:
  gen_lens_table.py --lenses data/lenses.json --lensfun data/lensfun/*.xml --output OUT.h
  gen_lens_table.py ... --check          # exit 1 if OUT.h differs from what would be written
  gen_lens_table.py ... --symbol NAME    # table name (default ps_lens_db; tests use another)
"""
import argparse
import hashlib
import json
import math
import os
import struct
import sys
import xml.etree.ElementTree as ET
from fractions import Fraction

FULL_FRAME_DIAGONAL_MM = math.sqrt(36.0 * 36.0 + 24.0 * 24.0)
OUTPUT_ASPECT = (3, 2)          # the Z 7II pixel-shift DNG frame (8256 x 5504, or 2x)
OUTPUT_CROP = Fraction(1)       # Z 7II: full frame
NAME = 48
MATCHES = 3
SERIALS = 2
WARP_TERMS = 15
VIG_TERMS = 5
VIG_STOPS = 32
# Exif FNumber values of 1/3-stop apertures as Nikon bodies record them (n/10).
THIRD_STOPS = [10, 11, 12, 14, 16, 18, 20, 22, 25, 28, 32, 35, 40, 45, 50, 56, 63, 71, 80, 90,
               100, 110, 130, 140, 160, 180, 200, 220]
VIG_DISTANCE = 1000.0
IDW_POWER = 3.5


def die(msg):
    sys.stderr.write("gen_lens_table: " + msg + "\n")
    sys.exit(2)


def bits(x):
    return struct.unpack(">Q", struct.pack(">d", float(x)))[0]


def c_string(s):
    if s is None:
        s = ""
    raw = s.encode("utf-8")
    if len(raw) >= NAME:
        die("name too long: %r" % s)
    if any(ch in s for ch in '"\\') or any(ord(ch) < 32 for ch in s):
        die("unsupported character in %r" % s)
    return '"' + s + '"'


def rational(text):
    n, d = text.split("/")
    n, d = int(n), int(d)
    if n < 0 or d <= 0 or n > 0xffffffff or d > 0xffffffff:
        die("bad rational " + text)
    return n, d


def e8(text, what):
    x = Fraction(text)
    if (x * 10 ** 8).denominator != 1:
        die("%s: coefficient %s has more than 8 decimals" % (what, text))
    v = int(x * 10 ** 8)
    if not -2 ** 31 <= v < 2 ** 31:
        die("%s: coefficient %s out of range" % (what, text))
    return v


# ----------------------------------------------------------------------------- Lensfun XML

def lens_geometry(lens):
    crop = Fraction(lens.findtext("cropfactor", "1").strip())
    txt = (lens.findtext("aspect-ratio") or "3:2").strip()     # Lensfun default 1.5
    aspect = Fraction(*[int(x) for x in txt.split(":")]) if ":" in txt else Fraction(txt)
    return crop, aspect


def load_lensfun(paths):
    """model name -> {"crop", "aspect", "entries": [(kind, element, path)], "paths": [...]}."""
    lenses = {}
    for p in paths:
        root = ET.parse(p).getroot()
        for lens in root.iter("lens"):
            crop, aspect = lens_geometry(lens)
            for m in lens.findall("model"):
                if not m.text or m.get("lang"):
                    continue
                name = m.text.strip()
                rec = lenses.setdefault(name, {"crop": crop, "aspect": aspect, "entries": [], "paths": []})
                if (rec["crop"], rec["aspect"]) != (crop, aspect):
                    die("%s: crop factor/aspect ratio differ between %s" % (name, ", ".join(rec["paths"] + [p])))
                if p not in rec["paths"]:
                    rec["paths"].append(p)
                cal = lens.find("calibration")
                if cal is None:
                    continue
                for kind in ("distortion", "tca", "vignetting"):
                    for el in cal.findall(kind):
                        rec["entries"].append((kind, el, p))
    return lenses


def same_focal(el, focal):
    f = el.get("focal")
    return f is not None and abs(float(f) - focal) <= 0.5


def unique(entries, key, what):
    """Drop exact duplicates (same attributes); two different entries with the same key die."""
    out = {}
    for el, path in entries:
        k = key(el)
        attrs = dict(el.attrib)
        if k in out:
            if out[k][0] != attrs:
                die("%s: two different entries for %s (%s, %s)" % (what, k, out[k][1], path))
            continue
        out[k] = (attrs, path)
    return out


def check_focal(rec, model, focal):
    for kind, el, p in rec["entries"]:
        if not same_focal(el, focal):
            die("%s: %s entry at focal %s in %s; zooms are not handled" % (model, kind, el.get("focal"), p))


def ptlens_of(rec, model, focal):
    ds = [(el, p) for kind, el, p in rec["entries"] if kind == "distortion"]
    u = unique(ds, lambda el: "distortion", model)
    if not u:
        return None
    attrs, path = u["distortion"]
    if attrs.get("model") != "ptlens":
        die("%s: distortion model %s is not handled" % (model, attrs.get("model")))
    return {"a": Fraction(attrs.get("a", "0")), "b": Fraction(attrs.get("b", "0")),
            "c": Fraction(attrs.get("c", "0")), "text": attrs, "path": path}


def tca_of(rec, model, focal):
    ts = [(el, p) for kind, el, p in rec["entries"] if kind == "tca"]
    u = unique(ts, lambda el: "tca", model)
    if not u:
        return None
    attrs, path = u["tca"]
    m = attrs.get("model")
    if m == "linear":
        v = {"vr": attrs.get("kr", "1"), "vb": attrs.get("kb", "1"), "cr": "0", "cb": "0", "br": "0", "bb": "0"}
    elif m == "poly3":
        v = {"vr": attrs.get("vr", "1"), "vb": attrs.get("vb", "1"), "cr": attrs.get("cr", "0"),
             "cb": attrs.get("cb", "0"), "br": attrs.get("br", "0"), "bb": attrs.get("bb", "0")}
    else:
        die("%s: TCA model %s is not handled" % (model, m))
    return {"model": m, "text": v, "path": path, "f": {k: Fraction(x) for k, x in v.items()}}


def vignetting_of(rec, model, focal):
    vs = [(el, p) for kind, el, p in rec["entries"] if kind == "vignetting"]
    u = unique(vs, lambda el: (float(el.get("aperture")), float(el.get("distance", "1000"))), model)
    out = []
    for (aperture, distance), (attrs, path) in sorted(u.items()):
        if attrs.get("model") != "pa":
            die("%s: vignetting model %s is not handled" % (model, attrs.get("model")))
        out.append({"aperture": aperture, "distance": distance,
                    "k": [float(attrs.get("k1", "0")), float(attrs.get("k2", "0")), float(attrs.get("k3", "0"))],
                    "text": attrs, "path": path})
    return out


# ----------------------------------------------------------------------------- polynomials

def pmul(p, q):
    r = [0.0] * (len(p) + len(q) - 1)
    for i, x in enumerate(p):
        for j, y in enumerate(q):
            r[i + j] += x * y
    return r


def padd(p, q):
    n = max(len(p), len(q))
    return [(p[i] if i < len(p) else 0.0) + (q[i] if i < len(q) else 0.0) for i in range(n)]


def pscale(p, k):
    return [x * k for x in p]


def peval(p, x):
    acc = 0.0
    for c in reversed(p):
        acc = acc * x + c
    return acc


def to_rho(poly_u, s):
    """Coefficients in u = s rho -> coefficients in rho (c_k * s * s ... left to right)."""
    out = []
    for k, c in enumerate(poly_u):
        x = c
        for _ in range(k):
            x *= s
        out.append(x)
    return out


def solve(m, v):
    """Gaussian elimination with partial pivoting."""
    n = len(v)
    a = [row[:] + [v[i]] for i, row in enumerate(m)]
    for col in range(n):
        piv = max(range(col, n), key=lambda r: abs(a[r][col]))
        a[col], a[piv] = a[piv], a[col]
        if a[col][col] == 0.0:
            die("singular fit")
        for r in range(col + 1, n):
            f = a[r][col] / a[col][col]
            for k in range(col, n + 1):
                a[r][k] -= f * a[col][k]
    x = [0.0] * n
    for r in range(n - 1, -1, -1):
        acc = a[r][n]
        for k in range(r + 1, n):
            acc -= a[r][k] * x[k]
        x[r] = acc / a[r][r]
    return x


def lawson(basis, ys, iterations=120):
    """Minimax fit sum k_i basis_i ~ y (Lawson's iteratively reweighted least squares)."""
    n = len(basis[0])
    points = len(ys)
    pairs = [(i, j) for i in range(n) for j in range(i, n)]
    prods = [[bi[i] * bi[j] for i, j in pairs] for bi in basis]
    rhs = [[bi[i] * y for i in range(n)] for bi, y in zip(basis, ys)]
    w = [1.0 / points] * points
    k = None
    for _ in range(iterations):
        acc = [0.0] * len(pairs)
        v = [0.0] * n
        for pr, rh, wi in zip(prods, rhs, w):
            for q in range(len(pairs)):
                acc[q] += wi * pr[q]
            for i in range(n):
                v[i] += wi * rh[i]
        m = [[0.0] * n for _ in range(n)]
        for q, (i, j) in enumerate(pairs):
            m[i][j] = m[j][i] = acc[q]
        k = solve(m, v)
        err = [abs(sum(k[i] * bi[i] for i in range(n)) - y) for bi, y in zip(basis, ys)]
        w = [wi * e for wi, e in zip(w, err)]
        total = sum(w)
        if total == 0.0:
            break
        w = [wi / total for wi in w]
    return k


def monotonic(ratio, points=20001):
    prev = -1.0
    for i in range(points):
        r = i / (points - 1)
        v = r * peval(ratio, r)
        if v <= prev:
            return False
        prev = v
    return True


# ----------------------------------------------------------------------------- vignetting

def lensfun_vignetting_terms(cals, aperture, distance=VIG_DISTANCE):
    """lens.cpp InterpolateVignetting for a prime (the focal axis drops out), in double."""
    total = 0.0
    terms = [0.0, 0.0, 0.0]
    smallest = float("inf")
    for c in cals:
        dist = math.sqrt((4.0 / c["aperture"] - 4.0 / aperture) ** 2 +
                         (0.1 / c["distance"] - 0.1 / distance) ** 2)
        if dist < 0.0001:
            return list(c["k"])
        smallest = min(smallest, dist)
        w = abs(1.0 / dist ** IDW_POWER)
        for i in range(3):
            terms[i] += w * c["k"][i]
        total += w
    if smallest > 1 or total <= 0:
        return None
    return [t / total for t in terms]


def fit_gain(k, t, points=301):
    """FixVignetteRadial k0..k4 for Lensfun pa terms k (r_pa = t rho). Returns (gain, max err)."""
    K = [k[0] * t ** 2, k[1] * t ** 4, k[2] * t ** 6]        # V(x) = 1 + K1 x + K2 x^2 + K3 x^3

    def V(x):
        return 1.0 + x * (K[0] + x * (K[1] + x * K[2]))

    # Chebyshev-Lobatto points on x in [0, 1] (dense near the ends, where minimax errors peak)
    xs = [0.5 - 0.5 * math.cos(math.pi * i / (points - 1)) for i in range(points)]
    for i in range(20001):
        if V(i / 20000.0) <= 0.0:
            die("vignetting model is not positive on the frame (k = %r)" % (k,))
    basis = [[V(x) * x ** (j + 1) for j in range(VIG_TERMS)] for x in xs]
    ys = [1.0 - V(x) for x in xs]
    g = lawson(basis, ys)
    worst = 0.0
    for i in range(20001):
        x = i / 20000.0
        gain = 1.0 + x * (g[0] + x * (g[1] + x * (g[2] + x * (g[3] + x * g[4]))))
        worst = max(worst, abs(gain * V(x) - 1.0))
    return g, worst


# ----------------------------------------------------------------------------- build

def build(args):
    with open(args.lenses, encoding="utf-8") as fh:
        spec = json.load(fh)
    lensfun = load_lensfun(args.lensfun)
    entries = []
    notes = []
    used_lensfun = []
    for L in spec["lenses"]:
        match = list(L["match"])
        if len(match) > MATCHES:
            die("too many match strings for " + L["model"])
        serials = list(L.get("constant_serials", []))
        if len(serials) > SERIALS:
            die("too many constant serials for " + L["model"])
        sp = [rational(x) for x in L["spec"]]
        e = {
            "make": L["make"], "model": L["model"], "match": match,
            "lens_id": int(L.get("lens_id", 0)), "shared": bool(L.get("lens_id_shared", False)),
            "spec": sp, "serials": serials, "planes": 0, "aspect": (0, 0),
            "kr": [[0.0] * WARP_TERMS for _ in range(3)],
            "pt_e8": [0, 0, 0], "tca_e8": [0] * 6, "scale_e8": 0, "vig_err_e9": 0, "vig": [],
        }
        lf_model = L.get("lensfun_model")
        if lf_model:
            if lf_model not in lensfun:
                die("Lensfun model %r not found in %s" % (lf_model, ", ".join(args.lensfun)))
            rec = lensfun[lf_model]
            focal_lo, focal_hi = sp[0][0] / sp[0][1], sp[1][0] / sp[1][1]
            if focal_lo != focal_hi:
                die("%s: zoom lenses are not handled" % lf_model)
            focal = focal_lo
            check_focal(rec, lf_model, focal)
            pt = ptlens_of(rec, lf_model, focal)
            tca = tca_of(rec, lf_model, focal)
            vig = vignetting_of(rec, lf_model, focal)
            if pt is None and tca is None and not vig:
                die("%s has no calibration data at %g mm" % (lf_model, focal))
            hugin_mm = FULL_FRAME_DIAGONAL_MM / float(rec["crop"]) / math.sqrt(float(rec["aspect"]) ** 2 + 1.0) / 2.0
            corner_mm = FULL_FRAME_DIAGONAL_MM / float(OUTPUT_CROP) / 2.0
            s = corner_mm / hugin_mm
            text = []
            worst = 0.0
            if pt is not None or tca is not None:
                if pt is not None:
                    a, b, c = pt["a"], pt["b"], pt["c"]
                    e["pt_e8"] = [e8(pt["text"].get(n, "0"), lf_model) for n in ("a", "b", "c")]
                    F = [float(1 - a - b - c), float(c), float(b), float(a)]
                    text.append("ptlens a=%s b=%s c=%s" % (pt["text"].get("a"), pt["text"].get("b"),
                                                           pt["text"].get("c")))
                else:
                    F = [1.0]
                planes = [F]
                if tca is not None:
                    tv = tca["f"]
                    uF = [0.0] + F                                   # u F(u)
                    rb = []
                    for col in ("r", "b"):
                        T = padd(padd([float(tv["v" + col])], pscale(uF, float(tv["c" + col]))),
                                 pscale(pmul(uF, uF), float(tv["b" + col])))
                        rb.append(pmul(F, T))
                    planes = [rb[0], F, rb[1]]                       # R, G, B
                    e["tca_e8"] = [e8(tca["text"][k], lf_model) for k in ("vr", "vb", "cr", "cb", "br", "bb")]
                    text.append("TCA %s %s" % (tca["model"], " ".join(
                        "%s=%s" % kv for kv in sorted(tca["text"].items()))))
                kr = []
                for poly in planes:
                    while len(poly) > 1 and poly[-1] == 0.0:
                        poly = poly[:-1]
                    if len(poly) > WARP_TERMS:
                        die("%s: warp polynomial degree %d > 14" % (lf_model, len(poly) - 1))
                    r = to_rho(poly, s)
                    if not monotonic(r):
                        die("%s: warp is not one-to-one on [0, 1]" % lf_model)
                    kr.append(r + [0.0] * (WARP_TERMS - len(r)))
                while len(kr) < 3:
                    kr.append([0.0] * WARP_TERMS)
                e.update(planes=len(planes), kr=kr, scale_e8=int(round(s * 1e8)))
            if vig:
                t = float(rec["crop"] / OUTPUT_CROP)                # r_pa = t rho
                max_ap = sp[2][0] / sp[2][1]
                for n10 in THIRD_STOPS:
                    N = n10 / 10.0
                    if N < max_ap * 0.95 or N > 22.0:
                        continue
                    k = lensfun_vignetting_terms(vig, N)
                    if k is None:
                        continue
                    g, err = fit_gain(k, t)
                    worst = max(worst, err)
                    e["vig"].append((n10, 10, g))
                if len(e["vig"]) > VIG_STOPS:
                    die("%s: too many vignetting stops" % lf_model)
                e["vig_err_e9"] = int(math.ceil(worst * 1e9))
                text.append("vignetting pa at f/%s (distance %s)" % (
                    ", f/".join("%g" % a for a in sorted(set(c["aperture"] for c in vig))),
                    ", ".join(sorted(set("%g" % c["distance"] for c in vig)))))
            e["aspect"] = OUTPUT_ASPECT
            note = "%s: Lensfun-format \"%s\" focal %g mm, cropfactor %s: %s." % (
                L["model"], lf_model, focal, rec["crop"], "; ".join(text))
            if e["planes"]:
                note += (" WarpRectilinear2 (%d plane%s) is the Lensfun model itself, s = %.9f." %
                         (e["planes"], "" if e["planes"] == 1 else "s", s))
            if e["vig"]:
                note += (" FixVignetteRadial at %d f-numbers f/%g..f/%g, gain fit max |gain x V - 1| = %.2e." %
                         (len(e["vig"]), e["vig"][0][0] / 10.0, e["vig"][-1][0] / 10.0, worst))
            notes.append(note)
            for p in rec["paths"]:
                if p not in used_lensfun:
                    used_lensfun.append(p)
        entries.append(e)
    return entries, notes, used_lensfun


def render(args, entries, notes, used_lensfun):
    out = []
    w = out.append
    base = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", ".."))  # repo root
    sym = args.symbol
    guard = sym.upper() + "_H"

    def rel(p):
        r = os.path.relpath(os.path.abspath(p), base)
        return os.path.basename(p) if r.startswith("..") else r
    if used_lensfun:
        w("/* SPDX-License-Identifier: CC-BY-SA-3.0 */")
    else:
        w("/* SPDX-License-Identifier: MIT */")
    w("/* GENERATED by tools/z7ii_pixelshift/scripts/gen_lens_table.py. Do not edit by hand.")
    w(" * Lens table for Nikon Z 7II pixel-shift DNGs (full frame, 3:2).")
    w(" * A full-frame (crop factor 1) calibration made on another Z-mount body applies to the")
    w(" * Z 7II unchanged: same mount, same 35.9 x 23.9 mm 3:2 format, same normalised radius.")
    w(" *")
    if used_lensfun:
        w(" * LICENCE: this file contains coefficients derived from Lensfun-format lens calibration")
        w(" * data, licensed under Creative Commons Attribution-ShareAlike 3.0 Unported")
        w(" * (https://creativecommons.org/licenses/by-sa/3.0/). Attribution: the Lensfun project")
        w(" * and its contributors, https://github.com/lensfun/lensfun . The coefficients were")
        w(" * adapted (converted to DNG WarpRectilinear2/FixVignetteRadial form) and this file is")
        w(" * distributed under the same licence. It is data, separate from the MIT code that")
        w(" * includes it (ps_lens.c). Any binary that contains this table must carry this notice")
        w(" * (see NOTICE at the repository root).")
        w(" *")
    w(" * Inputs (SHA-256):")
    for p in [args.lenses] + list(args.lensfun):
        with open(p, "rb") as fh:
            digest = hashlib.sha256(fh.read()).hexdigest()
        w(" *   %s  %s" % (digest[:16], rel(p).replace(os.sep, "/")))
    if notes:
        w(" *")
        w(" * Corrections:")
        for n in notes:
            words = n.split(" ")
            line = " *   "
            for word in words:
                if len(line) + len(word) + 1 > 96:
                    w(line.rstrip())
                    line = " *     "
                line += word + " "
            w(line.rstrip())
    w(" */")
    w("#ifndef " + guard)
    w("#define " + guard)
    w("")
    w('#include "ps_lens.h"')
    w("")
    w("#define %s_COUNT %du" % (sym.upper(), len(entries)))
    w("")
    w("static const ps_lens_entry %s[%s_COUNT] = {" % (sym, sym.upper()))

    def dbl_list(xs):
        return ", ".join("0x%016xull" % bits(x) for x in xs)
    for e in entries:
        w("    {")
        w("        %s, %s," % (c_string(e["make"]), c_string(e["model"])))
        w("        {%s}," % ", ".join(c_string(m) for m in e["match"] + [""] * (MATCHES - len(e["match"]))))
        w("        %du, %du, %du," % (e["lens_id"], 1 if e["shared"] else 0, e["planes"]))
        w("        {%s}," % ", ".join("%du, %du" % nd for nd in e["spec"]))
        w("        {%s}," % ", ".join("%du" % x for x in e["serials"] + [0] * (SERIALS - len(e["serials"]))))
        w("        {%du, %du}," % e["aspect"])
        w("        {")
        for plane in e["kr"]:
            used = max([i + 1 for i, x in enumerate(plane) if x != 0.0] or [0])
            if not used:
                w("            {0}, /* unused */")
                continue
            w("            {%s}," % dbl_list(plane[:used]))
            w("            /* %s */" % " ".join(repr(float(x)) for x in plane[:used]))
        w("        },")
        w("        {%s}, {%s}," % (", ".join("%d" % x for x in e["pt_e8"]),
                                   ", ".join("%d" % x for x in e["tca_e8"])))
        w("        %du, %du, %du," % (e["scale_e8"], e["vig_err_e9"], len(e["vig"])))
        if e["vig"]:
            w("        {")
            for n, d, g in e["vig"]:
                w("            {%du, %du, {%s}}, /* f/%g: %s */" % (
                    n, d, dbl_list(g), n / d, " ".join("%.6g" % x for x in g)))
            w("        }")
        else:
            w("        {{0u, 0u, {0}}}")
        w("    },")
    w("};")
    w("")
    w("#endif")
    return "\n".join(out) + "\n"


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--lenses", required=True)
    ap.add_argument("--lensfun", nargs="*", default=[])
    ap.add_argument("--output", required=True)
    ap.add_argument("--symbol", default="ps_lens_db", help="C name of the table (default ps_lens_db)")
    ap.add_argument("--check", action="store_true", help="compare instead of writing")
    args = ap.parse_args()
    if not args.symbol.isidentifier():
        die("bad --symbol " + args.symbol)
    entries, notes, used = build(args)
    text = render(args, entries, notes, used)
    if args.check:
        try:
            with open(args.output, encoding="utf-8") as fh:
                current = fh.read()
        except OSError:
            current = None
        if current != text:
            sys.stderr.write("gen_lens_table: %s is out of date\n" % args.output)
            return 1
        print("gen_lens_table: %s is up to date" % args.output)
        return 0
    with open(args.output, "w", encoding="utf-8") as fh:
        fh.write(text)
    for n in notes:
        print(n)
    print("wrote " + args.output)
    return 0


if __name__ == "__main__":
    sys.exit(main())
