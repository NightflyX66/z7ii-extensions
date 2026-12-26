#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Worst-case stack depth of native task entries in the camera module.

Inputs, per translation unit, built with the module flags (see check_stack.sh):
  STEM.o   object (disassembled with llvm-objdump for direct calls, libcalls and tail calls)
  STEM.su  clang -fstack-usage (frame size of every emitted function)
  STEM.ll  the same TU as optimised LLVM IR (-S -emit-llvm): calls through constant
           firmware addresses and the function type of every indirect call

Call graph: direct edges from the IR and from the disassembly (union). An indirect call is
resolved to every address-taken function of the module with the same IR function type,
unless an override names the targets. A call through a constant address is a firmware
(native) call: its stack use is unknown and is charged NATIVE_RESERVE bytes.

Checks (exit 1 on any failure):
  - every function reachable from an entry has a static frame size (no dynamic stack);
  - no recursion (no cycle) among the reachable functions;
  - every call target resolves to a module function or a firmware address;
  - for every entry: max(deepest pure module chain, deepest chain at a firmware call +
    native reserve) <= task stack - margin.

Standard library only (python3 on macOS).
"""
import argparse
import os
import re
import subprocess
import sys
from collections import defaultdict

CALL_RELOCS = {"R_ARM_THM_CALL", "R_ARM_THM_JUMP24", "R_ARM_CALL", "R_ARM_JUMP24",
               "R_ARM_THM_JUMP19", "R_ARM_PLT32"}
BRANCH_MNEMONICS = {"bl", "blx", "b.w", "b", "bne.w", "beq.w"}


def die(msg):
    print("stack_graph: " + msg, file=sys.stderr)
    sys.exit(2)


# ------------------------------------------------------------------ IR parsing

def split_top(s):
    """Split an argument list at top-level commas."""
    out, depth, cur = [], 0, []
    for ch in s:
        if ch in "([{<":
            depth += 1
        elif ch in ")]}>":
            depth -= 1
        if ch == "," and depth == 0:
            out.append("".join(cur).strip())
            cur = []
        else:
            cur.append(ch)
    if "".join(cur).strip():
        out.append("".join(cur).strip())
    return out


def arg_types(args):
    types = []
    for a in split_top(args):
        if a == "...":
            types.append("...")
            continue
        t = a.split()[0]
        if t.startswith("{") or t.startswith("<") or t.startswith("["):
            # aggregate type: take up to the matching bracket
            depth, i = 0, 0
            for i, ch in enumerate(a):
                if ch in "{<[":
                    depth += 1
                elif ch in "}>]":
                    depth -= 1
                    if depth == 0:
                        break
            t = a[:i + 1]
        types.append(t)
    return tuple(types)


def matching_paren(s, start):
    depth = 0
    for i in range(start, len(s)):
        if s[i] == "(":
            depth += 1
        elif s[i] == ")":
            depth -= 1
            if depth == 0:
                return i
    return -1


DEFINE_RE = re.compile(r'^define\s+(.*?)@("?[^"(\s]+"?)\(')
RET_SKIP = {"internal", "private", "dso_local", "hidden", "noundef", "zeroext", "signext",
            "nonnull", "noalias", "inreg", "local_unnamed_addr", "unnamed_addr", "fastcc",
            "arm_aapcscc", "arm_aapcs_vfpcc", "dllexport", "linkonce_odr", "weak", "protected",
            "available_externally"}


def ret_type(prefix):
    toks = [t for t in prefix.replace(",", " ").split() if t not in RET_SKIP and
            not t.startswith("align") and not t.startswith("dereferenceable") and
            not re.match(r"^\d+\)?$", t) and not t.startswith("range(") and not t.startswith("#")]
    return toks[-1] if toks else "void"


def parse_ll(path):
    """Returns (functions, address_taken, aliases): functions[name] = dict(local, sig, direct, native,
    indirect[list of sig]); address_taken = set of names."""
    funcs = {}
    aliases = {}
    cur = None
    taken = set()
    defined_sig = {}
    with open(path, encoding="utf-8", errors="replace") as fh:
        lines = fh.read().split("\n")
    for line in lines:
        if line.startswith("@") and " alias " in line:
            # Clang emits a stack-usage entry only for the implementation,
            # for example __aeabi_memclr8, while calls can use either name.
            alias = re.match(r'^@("?[\w.$]+"?) = .*?\balias\b.*?, ptr @("?[\w.$]+"?)\s*$', line)
            if alias:
                aliases[alias[1].strip('"')] = alias[2].strip('"')
        m = DEFINE_RE.match(line)
        if m:
            prefix, name = m.group(1), m.group(2).strip('"')
            p0 = line.index("(", m.end(2))
            p1 = matching_paren(line, p0)
            sig = (ret_type(prefix), arg_types(line[p0 + 1:p1]))
            local = " internal " in " " + prefix or " private " in " " + prefix
            cur = dict(name=name, local=local, sig=sig, direct=set(), native=set(), indirect=[])
            funcs[name] = cur
            defined_sig[name] = sig
            continue
        if cur is not None and line.startswith("}"):
            cur = None
            continue
        # Address-taken: any @fn reference that is not the callee of a call.
        body = line
        callee_spans = []
        if cur is not None:
            for cm in re.finditer(r"\b(?:tail |musttail |notail )?call\b|\binvoke\b", line):
                rest = line[cm.end():]
                # callee: first token that starts with @, %, or 'inttoptr' / 'ptr inttoptr'
                mm = re.search(r'(@"?[\w.$]+"?|%[\w.$]+|inttoptr\s*\(\s*i32\s+(\d+)\s+to\s+ptr\s*\))\s*\(', rest)
                if not mm:
                    continue
                before = rest[:mm.start()]
                callee = mm.group(1)
                abs_start = cm.end() + mm.start()
                callee_spans.append((abs_start, cm.end() + mm.end()))
                p0 = cm.end() + mm.end() - 1
                p1 = matching_paren(line, p0)
                args = line[p0 + 1:p1] if p1 > 0 else ""
                if callee.startswith("@"):
                    cname = callee[1:].strip('"')
                    if cname.startswith("llvm."):
                        continue
                    cur["direct"].add(cname)
                elif callee.startswith("%"):
                    cur["indirect"].append((ret_type(before), arg_types(args)))
                else:
                    cur["native"].add(int(mm.group(2)))
            # blank out callee tokens so they are not counted as address-taken
            for a, b in reversed(callee_spans):
                body = body[:a] + " " * (b - a) + body[b:]
        if line.startswith("define") or line.startswith("declare") or line.startswith(";"):
            continue
        for rm in re.finditer(r'@("?[\w.$]+"?)', body):
            taken.add(rm.group(1).strip('"'))
    return funcs, taken, aliases


# ------------------------------------------------------------------ object parsing

def parse_su(path):
    frames = {}
    if not os.path.exists(path):
        return frames
    with open(path) as fh:
        for line in fh:
            parts = line.rstrip("\n").split("\t")
            if len(parts) < 3:
                continue
            name = parts[0].rsplit(":", 1)[-1]
            frames[name] = (int(parts[1]), parts[2])
    return frames


def parse_obj(objdump, nm, path):
    """Returns (symbols{name: local?}, direct{func: set(names)}, indirect_sites{func: n})."""
    syms = {}
    out = subprocess.run([nm, path], capture_output=True, text=True, check=True).stdout
    for line in out.splitlines():
        parts = line.split()
        if len(parts) == 3 and parts[1] in "tT":
            syms[parts[2]] = parts[1] == "t"
    dis = subprocess.run([objdump, "-d", "-r", "--no-show-raw-insn", path],
                         capture_output=True, text=True, check=True).stdout
    direct, indirect, realign = defaultdict(set), defaultdict(int), {}
    func = None
    pending = None
    bfc = None
    for line in dis.splitlines():
        m = re.match(r"^[0-9a-f]+ <([^>]+)>:$", line)
        if m:
            func = m.group(1)
            pending = None
            continue
        if func is None:
            continue
        r = re.match(r"^\s+[0-9a-f]+:\s+(R_ARM_\w+)\s+(\S+)", line)
        if r:
            if pending is not None and r.group(1) in CALL_RELOCS:
                direct[func].discard(pending)
                direct[func].add(r.group(2))
            pending = None
            continue
        i = re.match(r"^\s+[0-9a-f]+:\s+(\S+)\s*(.*)$", line)
        if not i:
            continue
        mn, ops = i.group(1), i.group(2)
        pending = None
        # Stack realignment (over-aligned locals): "bfc rX, #0, #K" then "mov sp, rX" (or
        # "bic sp, sp, #M" in ARM state). -fstack-usage does not count the up to 2^K - 8
        # bytes the realignment can skip (the stack is 8-byte aligned at calls).
        b = re.match(r"^(r\d+|ip),\s*#0,\s*#(\d+)", ops) if mn == "bfc" else None
        if b:
            bfc = (b.group(1), int(b.group(2)))
            continue
        if mn == "mov" and bfc and re.match(r"^sp,\s*" + bfc[0] + r"\b", ops):
            realign[func] = max(realign.get(func, 0), (1 << bfc[1]) - 8)
        bk = re.match(r"^sp,\s*sp,\s*#(0x[0-9a-f]+|\d+)", ops) if mn == "bic" else None
        if bk:
            realign[func] = max(realign.get(func, 0), int(bk.group(1), 0) + 1 - 8)
        bfc = None
        if mn in ("blx", "bx") and re.match(r"^(r\d+|r1[0-2]|ip|sb|sl|fp)\b", ops):
            indirect[func] += 1
            continue
        if mn in BRANCH_MNEMONICS:
            t = re.search(r"<([^>+]+)(\+0x[0-9a-f]+)?>", ops)
            if t and t.group(1) != func:
                direct[func].add(t.group(1))
                pending = t.group(1)
            elif t:
                pending = "\0self"
    for f in direct:
        direct[f].discard("\0self")
    return syms, direct, indirect, realign


# ------------------------------------------------------------------ graph

def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("stems", nargs="+", help="STEM paths (STEM.o, STEM.su, STEM.ll)")
    ap.add_argument("--entry", action="append", default=[], help="task entry function (repeat)")
    ap.add_argument("--stack", type=int, default=8192, help="task stack bytes (default 8192)")
    ap.add_argument("--margin", type=int, default=1024, help="reserved for the task trampoline, "
                    "context save and exceptions (default 1024)")
    ap.add_argument("--native-reserve", type=int, default=2048,
                    help="bytes charged to every firmware call (default 2048)")
    ap.add_argument("--override", action="append", default=[],
                    help="CALLER=T1,T2: targets of the indirect calls in CALLER (all of them)")
    ap.add_argument("--type-override", action="append", default=[],
                    help="'SIG=T1,T2': targets of every indirect call of IR type SIG (as printed "
                    "in the errors, e.g. 'i32(ptr)') in callers without a caller override")
    ap.add_argument("--by-type", action="store_true",
                    help="resolve indirect calls without an override to every address-taken "
                    "function of the same IR type (very conservative); default: such a call is an error")
    ap.add_argument("--trace", action="append", default=[],
                    help="print the deepest chain from each entry to this function (repeat)")
    ap.add_argument("--report", type=int, default=0, help="also print the N largest frames")
    ap.add_argument("--objdump", default="llvm-objdump")
    ap.add_argument("--nm", default="llvm-nm")
    a = ap.parse_args()

    overrides = {}
    for o in a.override:
        k, v = o.split("=", 1)
        overrides[k] = [t for t in v.split(",") if t]
    type_overrides = {}
    for o in a.type_override:
        k, v = o.rsplit("=", 1)
        type_overrides[k.replace(" ", "")] = [t for t in v.split(",") if t]

    nodes = {}            # key -> info
    global_of = {}        # name -> key
    local_of = {}         # (tu, name) -> key
    taken_names = defaultdict(set)   # tu -> names referenced as values
    from concurrent.futures import ThreadPoolExecutor

    def load(stem):
        return parse_ll(stem + ".ll"), parse_su(stem + ".su"), parse_obj(a.objdump, a.nm, stem + ".o")

    with ThreadPoolExecutor(max_workers=os.cpu_count() or 4) as pool:
        loaded = list(pool.map(load, a.stems))
    tu_ir = []
    for tu, stem in enumerate(a.stems):
        (funcs, taken, aliases), frames, (syms, direct, indirect, realign) = loaded[tu]
        # Objdump can label the code by either symbol. Preserve the machine
        # calls and alignment adjustments regardless of the label it picked.
        for alias, body in aliases.items():
            if body not in funcs or body not in frames:
                continue
            funcs[alias] = funcs[body]
            frames[alias] = frames[body]
            direct[body] = direct[alias] = set(direct.get(body, ())) | set(direct.get(alias, ()))
            indirect[body] = indirect[alias] = max(indirect.get(body, 0), indirect.get(alias, 0))
            realign[body] = realign[alias] = max(realign.get(body, 0), realign.get(alias, 0))
        tu_ir.append(funcs)
        taken_names[tu] = taken
        for name, is_local in syms.items():
            key = (tu, name) if is_local else name
            ir = funcs.get(name, {})
            frame = frames.get(name)
            if frame is not None and realign.get(name):
                frame = (frame[0] + realign[name], frame[1])
            info = dict(name=name, tu=tu, stem=os.path.basename(stem), frame=frame,
                        realign=realign.get(name, 0),
                        direct=set(direct.get(name, ())) | set(ir.get("direct", ())),
                        native=set(ir.get("native", ())), indirect=list(ir.get("indirect", ())),
                        dis_indirect=indirect.get(name, 0), sig=ir.get("sig"))
            if is_local:
                local_of[(tu, name)] = key
            else:
                if name in global_of:
                    die(f"duplicate global {name}")
                global_of[name] = key
            nodes[key] = info

    locals_by_name = defaultdict(list)
    for (tu, name), key in local_of.items():
        locals_by_name[name].append(key)

    def resolve(tu, name):
        if (tu, name) in local_of:
            return local_of[(tu, name)]
        return global_of.get(name)

    def resolve_any(tu, name):
        """Override targets: NAME or NAME@STEM; a static function must be unique."""
        if "@" in name:
            name, stem = name.split("@", 1)
            hits = [k for k in locals_by_name.get(name, []) if nodes[k]["stem"] == stem]
            return hits[0] if len(hits) == 1 else None
        k = resolve(tu, name)
        if k is not None:
            return k
        hits = locals_by_name.get(name, [])
        return hits[0] if len(hits) == 1 else None

    def sig_str(sig):
        return f"{sig[0]}({','.join(sig[1])})"

    # Address-taken functions and their IR types.
    by_sig = defaultdict(set)
    for tu, names in taken_names.items():
        for n in names:
            k = resolve(tu, n)
            if k is not None and nodes[k]["sig"] is not None:
                by_sig[nodes[k]["sig"]].add(k)

    errors = []
    edges = {}
    for k, info in nodes.items():
        out = set()
        for c in info["direct"]:
            ck = resolve(info["tu"], c)
            if ck is None:
                out.add(("unresolved", c))
            else:
                out.add(ck)
        ind = set()
        if info["indirect"] or info["name"] in overrides:
            if info["name"] in overrides:
                for t in overrides[info["name"]]:
                    tk = resolve_any(info["tu"], t)
                    if tk is None:
                        errors.append(f"override target {t} of {info['name']} not found")
                    else:
                        ind.add(tk)
            elif a.by_type:
                for sig in info["indirect"]:
                    cands = by_sig.get(sig, set())
                    if not cands:
                        out.add(("unresolved", f"indirect {sig}"))
                    ind |= cands
            else:
                for sig in info["indirect"]:
                    st = sig_str(sig)
                    if st in type_overrides:
                        for t in type_overrides[st]:
                            tk = resolve_any(info["tu"], t)
                            if tk is None:
                                errors.append(f"type override target {t} ({st}) not found")
                            elif nodes[tk]["sig"] is not None and sig_str(nodes[tk]["sig"]) != st:
                                errors.append(f"type override target {t} is {sig_str(nodes[tk]['sig'])}, not {st}")
                            else:
                                ind.add(tk)
                    else:
                        out.add(("unresolved", "indirect call without an override: " + st))
        elif info["dis_indirect"] > 0 and not info["native"]:
            out.add(("unresolved", f"{info['dis_indirect']} indirect call(s) without IR"))
        info["ind"] = ind
        edges[k] = out | ind

    def label(k):
        n = nodes[k]
        return f"{n['name']}" + (f" [{n['stem']}]" if isinstance(k, tuple) else "")

    # Worst case: memoised DFS with an explicit stack (no Python recursion limit issues).
    memo = {}

    def worst(entry):
        # returns (module_depth, module_chain, native_depth, native_chain)
        WHITE, GREY, BLACK = 0, 1, 2
        color = defaultdict(int)
        stack = [(entry, iter(sorted(edges.get(entry, ()), key=str)))]
        color[entry] = GREY
        path = [entry]
        while stack:
            k, it = stack[-1]
            nxt = next(it, None)
            if nxt is not None:
                if isinstance(nxt, tuple) and nxt and nxt[0] == "unresolved":
                    errors.append(f"unresolved call in {label(k)}: {nxt[1]}")
                    continue
                if color[nxt] == GREY:
                    cyc = path[path.index(nxt):] + [nxt]
                    errors.append("recursion: " + " -> ".join(label(c) for c in cyc))
                    continue
                if color[nxt] == WHITE and nxt not in memo:
                    color[nxt] = GREY
                    path.append(nxt)
                    stack.append((nxt, iter(sorted(edges.get(nxt, ()), key=str))))
                continue
            stack.pop()
            path.pop()
            color[k] = BLACK
            info = nodes[k]
            if info["frame"] is None:
                errors.append(f"no -fstack-usage frame for {label(k)}")
                fs = 0
            else:
                fs = info["frame"][0]
                if info["frame"][1] != "static":
                    errors.append(f"{info['frame'][1]} stack in {label(k)}")
            best_m, chain_m = 0, []
            best_n, chain_n = -1, []
            if info["native"]:
                best_n, chain_n = 0, [("fw", ", ".join("0x%08x" % x for x in sorted(info["native"])))]
            for c in edges.get(k, ()):
                if isinstance(c, tuple) and c and c[0] == "unresolved":
                    continue
                if c not in memo:
                    continue   # cycle edge, already reported
                m, cm, n, cn = memo[c]
                if m > best_m:
                    best_m, chain_m = m, [c] + cm
                if n > best_n:
                    best_n, chain_n = n, [c] + cn
            memo[k] = (fs + best_m, chain_m, fs + best_n if best_n >= 0 else -1, chain_n)
        return memo[entry]

    budget = a.stack - a.margin
    fail = False
    print(f"task stack {a.stack} B, margin {a.margin} B, firmware call reserve {a.native_reserve} B "
          f"-> module chain limit {budget} B, module chain at a firmware call limit "
          f"{budget - a.native_reserve} B")
    for e in a.entry:
        ek = resolve(None, e)
        if ek is None:
            cands = [k for k in nodes if nodes[k]["name"] == e]
            if len(cands) != 1:
                die(f"entry {e}: {len(cands)} matches")
            ek = cands[0]
        m, cm, n, cn = worst(ek)
        total = max(m, n + a.native_reserve if n >= 0 else 0)
        ok = total <= budget
        fail |= not ok
        print(f"\nentry {label(ek)}: worst {total} B of {budget} B allowed "
              f"({'OK' if ok else 'OVER'}, headroom {budget - total} B)")
        print(f"  deepest module chain: {m} B")
        for c in [ek] + cm:
            print(f"    {nodes[c]['frame'][0] if nodes[c]['frame'] else '?':>5}  {label(c)}")
        if n >= 0:
            print(f"  deepest chain at a firmware call: {n} B + {a.native_reserve} B reserve")
            for c in [ek] + cn:
                if isinstance(c, tuple) and c[0] == "fw":
                    print(f"           firmware {c[1]}")
                else:
                    print(f"    {nodes[c]['frame'][0] if nodes[c]['frame'] else '?':>5}  {label(c)}")
        # reachable set summary
        seen, todo = set(), [ek]
        while todo:
            k = todo.pop()
            if k in seen or not (k in nodes):
                continue
            seen.add(k)
            todo.extend(c for c in edges.get(k, ()) if not (isinstance(c, tuple) and c and c[0] == "unresolved"))
        nat = set()
        for k in seen:
            nat |= nodes[k]["native"]
        # Longest path (bytes on the stack when a function is entered, its frame included):
        # DP over a topological order of the reachable DAG.
        indeg = defaultdict(int)
        succ = {k: [c for c in edges.get(k, ()) if c in seen] for k in seen}
        for k in seen:
            for c in succ[k]:
                indeg[c] += 1
        order, ready = [], [k for k in seen if indeg[k] == 0]
        while ready:
            k = ready.pop()
            order.append(k)
            for c in succ[k]:
                indeg[c] -= 1
                if indeg[c] == 0:
                    ready.append(c)
        depth = {k: 0 for k in seen}
        pred = {}
        depth[ek] = (nodes[ek]["frame"] or (0,))[0]
        for k in order:
            for c in succ[k]:
                d = depth[k] + (nodes[c]["frame"] or (0,))[0]
                if d > depth[c]:
                    depth[c], pred[c] = d, k
        for t in a.trace:
            for k in [k for k in seen if nodes[k]["name"] == t]:
                chain, x = [], k
                while x is not None:
                    chain.append(x)
                    x = pred.get(x)
                print(f"  deepest chain to {label(k)}: {depth[k]} B: " +
                      " <- ".join(f"{label(c)} {(nodes[c]['frame'] or (0,))[0]}" for c in chain))
        at_fw = defaultdict(lambda: (-1, None))
        for k in seen:
            for x in nodes[k]["native"]:
                if depth[k] > at_fw[x][0]:
                    at_fw[x] = (depth[k], k)
        top = sorted(at_fw.items(), key=lambda kv: -kv[1][0])[:8]
        if top:
            print("  module stack at firmware calls (deepest first): " +
                  ", ".join(f"0x{x:08x} {d} B in {label(k)}" for x, (d, k) in top))
        ra = sorted(f"{label(k)} +{nodes[k]['realign']}" for k in seen if nodes[k]["realign"])
        if ra:
            print("  stack realignment counted (bytes added to the -fstack-usage frame): " + ", ".join(ra))
        ind = sorted({label(k) for k in seen if nodes[k]["indirect"] or nodes[k]["name"] in overrides})
        print(f"  reachable: {len(seen)} functions, {len(nat)} firmware addresses, "
              f"indirect calls in {len(ind)} functions")
        for name in ind:
            k = next(x for x in seen if label(x) == name)
            how = "caller override" if nodes[k]["name"] in overrides else (
                "by type" if a.by_type else "type override")
            print(f"    {name} -> ({how}) " + ", ".join(sorted(label(t) for t in nodes[k]["ind"])))
        if a.report:
            big = sorted(seen, key=lambda k: -(nodes[k]["frame"] or (0,))[0])[:a.report]
            print("  largest frames: " + ", ".join(f"{label(k)} {nodes[k]['frame'][0]}" for k in big))
    if errors:
        fail = True
        print("\nerrors:")
        for e in sorted(set(errors)):
            print("  " + e)
    print("\ncheck_stack: " + ("FAILED" if fail else "OK"))
    return 1 if fail else 0


if __name__ == "__main__":
    sys.exit(main())
