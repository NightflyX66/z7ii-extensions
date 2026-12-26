# SPDX-License-Identifier: MIT
"""Export trained People two-stage checkpoints to extensions/plugins/people_af/people_twostage_stage{1,2}_weights.h."""

from __future__ import annotations

import argparse
from pathlib import Path

import numpy as np
import torch

from model import FixedPeopleStage1Runner, FixedPeopleStage2Runner, PeopleStage1S4, PeopleStage2Rect
from q9_ops import format_c_array, reorder_weights

REPO_ROOT = Path(__file__).resolve().parents[2]
DEFAULT_OUT_DIR = REPO_ROOT / "extensions/plugins/people_af"

S1_ORDER = [
    ("stem", "stem", False, 1),
    ("s4_dw", "s4_dw", True, 1),
    ("p3.0", "p3_dw", True, 2),
    ("p3.1", "p3_pw", False, 1),
    ("p4.0", "p4_dw", True, 2),
    ("p4.1", "p4_pw", False, 1),
    ("p5_down.0", "p5_dw", True, 2),
    ("p5_down.1", "p5_pw", False, 1),
    ("p5_ctx.depth", "p5_ctx_dw", True, 1),
    ("p5_ctx.expand", "p5_ctx_exp", False, 1),
    ("p5_ctx.project", "p5_ctx_prj", False, 1),
    ("p6_dw", "p6_dw", True, 2),
    ("p6_exp", "p6_exp", False, 1),
    ("p6_mid", "p6_mid", False, 1),
    ("p6_prj", "p6_prj", False, 1),
    ("fpn_p5_to_p4", "fpn_p5_p4", False, 1),
    ("fpn_p4_smooth", "fpn_p4_dw", True, 1),
    ("fpn_p4_to_p3", "fpn_p4_p3", False, 1),
    ("fpn_p3_smooth", "fpn_p3_dw", True, 1),
    ("head_p4", "head_p4", False, 1),
    ("head", "head_p3", False, 1),
]

S2_ORDER = [
    ("stem", "stem", False, 1),
    ("p1.0", "p1_dw", True, 1),
    ("p1.1", "p1_pw", False, 1),
    ("p2.0", "p2_dw", True, 2),
    ("p2.1", "p2_pw", False, 1),
    ("p3.0", "p3_dw", True, 2),
    ("p3.1", "p3_pw", False, 1),
    ("p3_ctx.0", "p3_ctx_dw", True, 1),
    ("p3_ctx.1", "p3_ctx_pw", False, 1),
    ("fpn_32", "fpn_32", False, 1),
    ("fpn_2_dw", "fpn_2_dw", True, 1),
    ("fpn_21", "fpn_21", False, 1),
    ("fpn_1_dw", "fpn_1_dw", True, 1),
    ("head", "head", False, 1),
]


def _export_header(path: Path, guard: str, prefix: str, ordered_layers: list, runner_layers: dict, pad_last_to_16: bool) -> None:
    parts = [
        "/* SPDX-License-Identifier: MIT */",
        f"#ifndef {guard}",
        f"#define {guard}",
        "",
        "#include <stdint.h>",
        '#include "../bird_af/bird_twostage_conv.h"',
        "",
    ]
    descs = []
    total_bytes = 0
    for idx, (key, cname, is_dw, stride) in enumerate(ordered_layers):
        fl = runner_layers[key]
        w_raw = fl.w_f64.detach().cpu().numpy()
        b_raw = fl.b_f64.detach().cpu().numpy()
        assert np.max(np.abs(w_raw - np.round(w_raw))) == 0.0
        assert np.max(np.abs(b_raw - np.round(b_raw))) == 0.0
        w_np = np.round(w_raw).astype(np.int64)
        b_np = np.round(b_raw).astype(np.int64)
        shift = int(fl.shift)
        assert shift >= 11, f"{key} weight_shift={shift} < 11"
        assert int(np.abs(w_np).max()) <= 32767
        in_max = 512 if idx == 0 else 8191
        worst_acc = in_max * np.abs(w_np).reshape(w_np.shape[0], -1).sum(axis=1) + np.abs(b_np) + (1 << (shift - 1))
        assert int(worst_acc.max()) < 2147483647, f"{key} 32-bit accumulator overflow"

        if pad_last_to_16 and idx == len(ordered_layers) - 1 and w_np.shape[0] < 16:
            pad_c = 16 - w_np.shape[0]
            w_np = np.concatenate([w_np, np.zeros((pad_c, *w_np.shape[1:]), dtype=np.int64)], axis=0)
            b_np = np.concatenate([b_np, np.zeros((pad_c,), dtype=np.int64)], axis=0)

        w_c = reorder_weights(w_np, is_dw).astype(np.int16)
        b_c = b_np.astype(np.int32)
        in_ch = int(w_np.shape[0]) if is_dw else int(w_np.shape[1])
        out_ch = int(w_np.shape[0])
        ksize = 3 if is_dw else 1
        w_sym = f"{prefix}_{cname}_w"
        b_sym = f"{prefix}_{cname}_b"
        parts.append(format_c_array("int16_t", w_sym, w_c, cols=16))
        parts.append(format_c_array("int32_t", b_sym, b_c, cols=8))
        parts.append("")
        descs.append(
            f"    {{{w_sym}, {b_sym}, {in_ch}u, {out_ch}u, {ksize}u, {stride}u, {1 if is_dw else 0}u, {shift}u}}, /* {idx}: {cname} */"
        )
        total_bytes += w_c.nbytes + b_c.nbytes

    parts.append(f"static const struct bird_ts_layer {prefix}_layers[{len(descs)}] = {{")
    parts.extend(descs)
    parts.append("};")
    parts.append("")
    parts.append(f"#endif /* {guard} */")
    parts.append("")
    text = "\n".join(parts).replace("\r\n", "\n").replace("\n", "\r\n")
    assert all(ord(c) < 128 for c in text), "Non-ASCII detected"
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(text.encode("ascii"))
    print(f"Exported {path} ({path.stat().st_size:,} B, layers={len(descs)}, payload={total_bytes:,} B)")


def main() -> None:
    ap = argparse.ArgumentParser(description="Export People two-stage Stage 1 & Stage 2 checkpoints to C headers.")
    ap.add_argument("--stage1", type=Path, required=True, help="Stage 1 checkpoint (.pt).")
    ap.add_argument("--stage2", type=Path, required=True, help="Stage 2 checkpoint (.pt).")
    ap.add_argument("--out-dir", type=Path, default=DEFAULT_OUT_DIR, help="Output directory for C weight headers.")
    args = ap.parse_args()

    ck1 = torch.load(args.stage1, map_location="cpu", weights_only=False)
    sd1 = ck1["model"] if isinstance(ck1, dict) and "model" in ck1 else ck1
    deploy1 = not any("rbr_3x3" in k for k in sd1)
    m1 = PeopleStage1S4(s4_ch=16, p3_ch=24, p6_ch=96, use_s4_dw=True, use_p3_smooth=True, dual_head=True, deploy=deploy1).eval()
    m1.load_state_dict(sd1, strict=True)
    r1 = FixedPeopleStage1Runner(m1, torch.device("cpu"))
    _export_header(
        args.out_dir / "people_twostage_stage1_weights.h",
        "Z72_PEOPLE_TWOSTAGE_STAGE1_WEIGHTS_H",
        "people_ts_s1",
        S1_ORDER,
        r1.layers,
        pad_last_to_16=False,
    )

    ck2 = torch.load(args.stage2, map_location="cpu", weights_only=False)
    sd2 = ck2["model"] if isinstance(ck2, dict) and "model" in ck2 else ck2
    m2 = PeopleStage2Rect().eval()
    m2.load_state_dict(sd2, strict=True)
    r2 = FixedPeopleStage2Runner(m2, torch.device("cpu"))
    _export_header(
        args.out_dir / "people_twostage_stage2_weights.h",
        "Z72_PEOPLE_TWOSTAGE_STAGE2_WEIGHTS_H",
        "people_ts_s2",
        S2_ORDER,
        r2.layers,
        pad_last_to_16=True,
    )


if __name__ == "__main__":
    main()
