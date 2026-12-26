#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Card and power fault matrix for the pixel_merge camera glue (card_sim, see card_sim.c).

For each scenario a fresh simulated card is made in WORKDIR (the source NEFs are symlinks to
read-only inputs), card_sim runs one merge with one fault, and the card is checked:
  - sources: no write-capable access to \\DCIM\\ (violations=0), symlinks and input hashes
    unchanged (hashes checked once at the end);
  - output: on success exactly one new PSnnnnnn.<ext>, identical to the fault-free output;
    on failure no new final file; a .TMP may stay only when the card was removed or power
    was lost (the delete cannot run), and must not stay otherwise;
  - power loss: a final file, if present, is complete (identical to the fault-free output);
  - no hang (watchdog), no leaked handle, and the status maps to a result label of menu.c;
  - next power-on / card reinserted: a fault-free merge on the same card must succeed.
Usage: faults.py CARD_SIM WORKDIR PACKED_NEF [LOSSLESS_NEF] [--quick] [--jobs N]
Exit status 0 when every scenario passes. Prints one line per scenario."""
import hashlib
import os
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

STATUS = {0: "saved", 0x10C: "Memory card read error", 0x10D: "Merge failed (layout)",
          0x10E: "Not enough memory", 0x10F: "Merge failed (output)", 0x110: "Cancelled",
          0x111: "Merge failed (decode)", 0x112: "Frames not aligned", 0x113: "Shooting settings differ"}
EXT = {"fast": "DNG", "adaptive": "DNG", "dng": "DNG", "tif": "TIF", "jpeg": "JPG", "nefx": "NEFX"}

# Reported free space in pool 1 (same value as camera_glue_harness): room for the read-ahead.
BATCH = (("HARNESS_POOL1_FREE", 22233024),)


def sha(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 22), b""):
            h.update(block)
    return h.hexdigest()


def make_card(root, nef, frames, prefill=()):
    if os.path.exists(root):
        shutil.rmtree(root)
    dcim = os.path.join(root, "B", "DCIM", "100NZ7_2")
    os.makedirs(dcim)
    for i in range(frames):
        os.symlink(nef, os.path.join(dcim, "DSC_%04u.NEF" % (i + 2)))
    if prefill:
        # Files already in B:\Synthesis (earlier merges or stale .TMP files).
        syn = os.path.join(root, "B", "Synthesis")
        os.makedirs(syn)
        for name in prefill:
            with open(os.path.join(syn, name), "wb") as f:
                f.write(b"earlier file")


def listing(root):
    syn = os.path.join(root, "B", "Synthesis")
    if not os.path.isdir(syn):
        return {}
    return {n: os.path.getsize(os.path.join(syn, n)) for n in sorted(os.listdir(syn))}


def parse(out):
    line = [l for l in out.splitlines() if l.startswith("status=")]
    if not line:
        return {}
    d = {}
    for kv in line[-1].split():
        k, _, v = kv.partition("=")
        d[k] = v
    return d


def run(sim, fmt, frames, card, env, timeout=900):
    e = dict(os.environ)
    e.update({k: str(v) for k, v in env.items()})
    e.setdefault("FAULT_TIMEOUT", "600")
    p = subprocess.run([sim, fmt, str(frames), card], env=e, capture_output=True, text=True,
                       timeout=timeout)
    return p.returncode, p.stdout, p.stderr


class Matrix:
    def __init__(self, sim, work, nefs):
        self.sim, self.work, self.nefs = sim, work, nefs
        self.baseline = {}
        self.results = []
        self.counter = 0

    def base(self, fmt, frames, nef, setup=()):
        """Fault-free run. setup: extra (name, value) environment pairs, e.g. BATCH below."""
        key = (fmt, frames, nef, setup)
        if key in self.baseline:
            return self.baseline[key]
        card = os.path.join(self.work, "base_%s_%u_%s" % (fmt, frames, os.path.basename(nef)))
        card += "".join("_" + str(v) for _, v in setup)
        make_card(card, nef, frames)
        trace = card + ".trace"
        rc, out, err = run(self.sim, fmt, frames, card, {**dict(setup), "FAULT_TRACE": trace})
        d = parse(out)
        files = listing(card)
        name = [n for n in files if not n.endswith(".TMP")]
        assert rc == 0 and d.get("status") == "0" and len(name) == 1, (fmt, out, err, files)
        digest = sha(os.path.join(card, "B", "Synthesis", name[0]))
        ops = []
        with open(trace) as f:
            for line in f:
                i, kind, target, nbytes, pct = line.split()
                ops.append((int(i), kind, target, int(nbytes), int(pct)))
        writes = [o for o in ops if o[1] in ("write", "write_at")]
        total = sum(o[3] for o in writes)
        info = {"name": name[0], "size": files[name[0]], "sha": digest, "ops": ops, "total": total,
                "polls": int(d["polls"]), "assisted": int(d["assisted"]), "header": writes[0][3] if writes else 0}
        shutil.rmtree(card)
        os.remove(trace)
        self.baseline[key] = info
        return info

    def scenario(self, label, fmt, frames, nef, env, expect=None, prefill=(), setup=()):
        b = self.base(fmt, frames, nef, setup)
        self.counter += 1
        card = os.path.join(self.work, "case%04u" % self.counter)
        make_card(card, nef, frames, prefill)
        before = listing(card)
        kept = {n: sha(os.path.join(card, "B", "Synthesis", n)) for n in before if not n.endswith(".TMP")}
        try:
            rc, out, err = run(self.sim, fmt, frames, card, {**dict(setup), **env})
        except subprocess.TimeoutExpired:
            rc, out, err = 76, "status=hang", "timeout"
        d = parse(out)
        after = listing(card)
        new = {n: s for n, s in after.items() if n not in before}
        problems = []
        status = d.get("status", "?")
        power = rc == 75
        if rc == 76 or status == "hang":
            problems.append("HANG")
        if d.get("violations", "0") != "0":
            problems.append("write access to DCIM")
        if d.get("open_handles", "0") != "0":
            problems.append("leaked handle")
        if not power and status != "?":
            code = int(status, 16)
            if code not in STATUS:
                problems.append("status %s has no result label" % status)
        finals = [n for n in new if not n.endswith(".TMP")]
        tmps = [n for n in after if n.endswith(".TMP")]
        removed_or_power = power or env.get("FAULT_KIND") == "remove"
        for n in finals:
            path = os.path.join(card, "B", "Synthesis", n)
            if sha(path) != b["sha"]:
                problems.append("final %s differs from the fault-free output" % n)
        if not power and status == "0x0":
            status = "0"
        if not power and status == "0" and len(finals) != 1:
            problems.append("saved but %u final files" % len(finals))
        if not power and status not in ("0", "?") and finals:
            problems.append("failed but a final file was left")
        new_tmps = [n for n in tmps if n not in before]
        if new_tmps and not removed_or_power:
            problems.append("TMP left: %s" % new_tmps)
        for n, h in kept.items():
            path = os.path.join(card, "B", "Synthesis", n)
            if not os.path.exists(path) or sha(path) != h:
                problems.append("earlier output %s replaced or deleted" % n)
        if expect and not power and status != expect:
            problems.append("status %s, expected %s" % (status, expect))
        # Next power-on or card reinserted: a fault-free merge must still work.
        retry = ""
        if new_tmps or power or env.get("FAULT_KIND") == "remove":
            rc2, out2, _ = run(self.sim, fmt, frames, card, dict(setup))
            d2 = parse(out2)
            after2 = listing(card)
            new2 = [n for n in after2 if n not in after and not n.endswith(".TMP")]
            ok2 = d2.get("status") in ("0", "0x0") and len(new2) == 1 and \
                sha(os.path.join(card, "B", "Synthesis", new2[0])) == b["sha"]
            stale = [n for n in after2 if n.endswith(".TMP")]
            retry = "; next run %s%s%s" % ("saved " + new2[0] if ok2 else "FAILED " + out2.strip(),
                                          ", stale " + ",".join(stale) if stale else "",
                                          "" if not stale else " (never deleted)")
            if not ok2:
                problems.append("next run failed")
        shutil.rmtree(card)
        if power:
            outcome = "power cut, card: %s" % (", ".join("%s %u B" % (n, s) for n, s in after.items()) or "no output")
        else:
            text = STATUS.get(int(status, 16) if status not in ("?", "hang") else -1, status)
            outcome = "status %s (%s), card: %s" % (status, text,
                                                   ", ".join("%s %u B" % (n, s) for n, s in after.items()) or "no output")
        line = "%s %-58s %s%s" % ("FAIL" if problems else "ok  ", label_fmt(label, fmt, frames, nef, setup),
                                    outcome, retry)
        if problems:
            line += "  <-- " + "; ".join(problems)
        return line, not problems


def label_fmt(label, fmt, frames, nef, setup=()):
    kind = "lossless" if "0027" in os.path.basename(nef) else "packed"
    if setup:
        kind += " batch, helper " + ("on" if dict(setup)["HARNESS_HELPER"] else "absent")
    return "%s x%u %s: %s" % (fmt, frames, kind, label)


def pick(ops, kind, where):
    sel = [o for o in ops if o[1] == kind]
    if not sel:
        return []
    if where == "first":
        return [sel[0]]
    if where == "last":
        return [sel[-1]]
    return [sel[len(sel) // 2]]


def plan(m, fmt, frames, nef, quick, setup=()):
    b = m.base(fmt, frames, nef, setup)
    ops = b["ops"]
    cases = []
    first_create = next(o[0] for o in ops if o[1] == "create")
    # Reads: before the output exists (prepare/alignment) and while writing.
    reads_before = [o for o in ops if o[1] == "read" and o[0] < first_create]
    reads_after = [o for o in ops if o[1] == "read" and o[0] > first_create]
    points = []
    if reads_before:
        points += [("read, merge_prepare (first read)", reads_before[0]),
                   ("read, alignment pass", reads_before[len(reads_before) * 2 // 3])]
    if reads_after:
        points += [("read mid-frame while writing", reads_after[len(reads_after) // 2]),
                   ("read, last band", reads_after[-1])]
    writes = [o for o in ops if o[1] == "write"]
    points += [("output lookup (Synthesis)", next(o for o in ops if o[1] == "lookup")),
               ("name probe open", next(o for o in ops if o[1] == "open" and "Synthesis" in o[2])),
               ("create .TMP", next(o for o in ops if o[1] == "create")),
               ("write header (IFDs, opcode list)", writes[0]),
               ("write first strip chunk", writes[1]),
               ("write middle strip", writes[len(writes) // 2]),
               ("write last strip", writes[-1]),
               ("close .TMP", next(o for o in ops if o[1] == "close_out")),
               ("rename .TMP -> final", next(o for o in ops if o[1] == "rename"))]
    for o in ops:
        if o[1] in ("open_rw", "write_at"):
            points.append(("%s (in-place preview)" % o[1], o))
            break
    if quick:
        points = [p for p in points if p[0].startswith(("read mid", "write middle", "rename", "create"))]
    for name, o in points:
        kinds = ["error", "remove", "power"]
        if o[1] in ("read", "write", "write_at"):
            kinds.insert(1, "short")
        for k in kinds:
            env = {"FAULT_AT": o[0], "FAULT_KIND": k, "FAULT_SEED": o[0]}
            cases.append(("%s %s (op %u)" % (k, name, o[0]), env, None))
    # Power cut at random operations of the write phase.
    if not quick:
        for i, frac in enumerate((0.1, 0.37, 0.61, 0.83, 0.97)):
            o = writes[int(len(writes) * frac)]
            cases.append(("power at random write (op %u, %.0f %%)" % (o[0], 100 * frac),
                          {"FAULT_AT": o[0], "FAULT_KIND": "power", "FAULT_SEED": 1000 + i}, None))
    # Card full: free space ends inside the header, at its end, inside the strips, one byte
    # short of the whole file and exactly at it.
    total, header = b["total"], b["header"]
    fulls = [(0, "no free space"), (header // 2, "inside the header"), (header, "at the header end"),
             (header + 1, "header + 1 byte"), (total // 2, "middle of the strips"),
             (total - 1, "one byte short"), (total, "exact fit")]
    if quick:
        fulls = [fulls[1], fulls[4], fulls[6]]
    for free, name in fulls:
        want = "0" if free >= total else "0x10f"
        cases.append(("card full: %s (%u B free)" % (name, free), {"FAULT_FREE": free}, want))
        if not quick and 0 < free < total:
            cases.append(("card full, short count: %s" % name, {"FAULT_FREE": free, "FAULT_FULL": "short"},
                          want))
    # Cancel at many stop polls (geometric), and just after the last one.
    n = b["polls"]
    polls = sorted({1, 2, 3} | {int(1.6 ** k) for k in range(2, 40) if int(1.6 ** k) < n} | {n - 1, n, n + 1})
    if quick:
        polls = [1, n // 3, n // 2, n]
    # The number of polls in parallel mode depends on how many offers the
    # helper claims. Anchor late cancellation to actual progress, including
    # the check after close but before rename, instead of a previous run's n.
    if str(dict(setup).get("HARNESS_HELPER", os.getenv("HARNESS_HELPER"))) == "1":
        polls = [p for p in polls if p <= n // 2]
        for pct in (25, 65, 98, 100):
            cases.append(("cancel at %u%%" % pct, {"FAULT_CANCEL_PERCENT": pct},
                          "0x110" if pct < 100 else "0"))
    for p in polls:
        want = "0" if p > n else "0x110"
        cases.append(("cancel at stop poll %u of %u" % (p, n), {"FAULT_CANCEL": p}, want))
    return [(fmt, frames, nef, c, (), setup) for c in cases]


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    quick = "--quick" in sys.argv
    jobs = 4
    for i, a in enumerate(sys.argv):
        if a == "--jobs":
            jobs = int(sys.argv[i + 1])
            args.remove(sys.argv[i + 1])
    sim, work = args[0], args[1]
    packed = args[2]
    lossless = args[3] if len(args) > 3 else None
    os.makedirs(work, exist_ok=True)
    inputs = [p for p in (packed, lossless) if p]
    hashes = {p: sha(p) for p in inputs}
    m = Matrix(sim, work, inputs)
    todo = plan(m, "fast", 4, packed, quick)
    todo += plan(m, "adaptive", 4, packed, True)
    # The read-ahead of the standard formats needs reported space in pool 1. Without these
    # runs neither it nor the second core is ever executed here.
    plain = m.base("tif", 4, packed)
    for helper in (0, 1):
        setup = BATCH + (("HARNESS_HELPER", helper),)
        b = m.base("tif", 4, packed, setup)
        assert b["sha"] == plain["sha"], "the read-ahead changes the output"
        # Four files stay open, so only the order of the reads tells the two paths apart.
        assert [o[1:3] for o in b["ops"]] != [o[1:3] for o in plain["ops"]], "no read-ahead"
        assert (b["assisted"] > 0) == bool(helper), "helper claimed %u slices" % b["assisted"]
        todo += plan(m, "tif", 4, packed, True, setup)
    fast = BATCH + (("HARNESS_HELPER", 1),)
    assert m.base("fast", 4, packed, fast)["assisted"] > 0, "no helper in the advanced merge"
    todo += plan(m, "fast", 4, packed, True, fast)
    if lossless:
        todo += plan(m, "fast", 4, lossless, True)
    if not quick:
        todo += plan(m, "fast", 8, packed, True)
        for fmt in ("dng", "tif", "jpeg"):
            todo += plan(m, fmt, 4, packed, True)
    # Files already on the card: stale .TMP files from earlier power losses (one, every name
    # slot), and an earlier merge whose name probe fails with a read error.
    stale = ["PS%02u0002.TMP" % n for n in range(100)]
    probe = next(o[0] for o in m.base("fast", 4, packed)["ops"] if o[1] == "open" and "Synthesis" in o[2])
    extra = [("fast", 4, packed, ("1 stale .TMP on the card", {}, "0"), stale[:1], ()),
             ("fast", 4, packed, ("100 stale .TMP files (every name slot)", {}, None), stale, ()),
             ("fast", 4, packed, ("earlier PS000002.DNG, its name probe fails",
                                  {"FAULT_AT": probe, "FAULT_KIND": "error"}, None), ["PS000002.DNG"], ())]
    good = True
    lines = []

    def job(item):
        fmt, frames, nef, (label, env, want), stale, setup = item
        return m.scenario(label, fmt, frames, nef, env, want, stale, setup)

    with ThreadPoolExecutor(max_workers=jobs) as pool:
        for line, ok in pool.map(job, todo + extra):
            print(line, flush=True)
            lines.append(line)
            good &= ok
    for p, h in hashes.items():
        if sha(p) != h:
            print("FAIL source %s changed" % p)
            good = False
    print("scenarios: %u, failures: %u; source NEFs unchanged: %s" %
          (len(lines), sum(1 for l in lines if l.startswith("FAIL")),
           all(sha(p) == h for p, h in hashes.items())))
    return 0 if good else 1


if __name__ == "__main__":
    sys.exit(main())
