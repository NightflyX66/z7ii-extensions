# SPDX-License-Identifier: MIT
"""Export trained Bird two-stage checkpoints to extensions/plugins/bird_af/bird_twostage_stage{1,2}_weights.h."""

from __future__ import annotations

import argparse
from pathlib import Path

import numpy as np
import torch

from model import BirdStage1, BirdStage2, FixedBirdStage1Runner, FixedBirdStage2Runner
from q9_ops import fold_conv_bn_to_fixed

REPO_ROOT = Path(__file__).resolve().parents[2]
DEFAULT_OUT_DIR = REPO_ROOT / "extensions/plugins/bird_af"


def _fmt_array(name: str, ctype: str, arr: np.ndarray, cols: int = 16) -> str:
    flat = arr.ravel()
    lines = [f"static _Alignas(4) const {ctype} {name}[{len(flat)}] = {{"]
    for i in range(0, len(flat), cols):
        lines.append("    " + ",".join(str(int(v)) for v in flat[i : i + cols]) + ",")
    lines.append("};")
    return "\n".join(lines)


def _export_stage(layers_def, prefix: str, guard: str, title: str, out_path: Path) -> None:
    lines = [
        "/* SPDX-License-Identifier: MIT */",
        f"/* Auto-generated {title} quantized weights -- DO NOT EDIT. */",
        f"#ifndef {guard}",
        f"#define {guard}",
        "",
        "#include <stdint.h>",
        '#include "bird_twostage_conv.h"',
        "",
    ]
    table_entries = []
    min_shift = 99
    max_acc = 0.0
    for idx, (lname, conv, bn) in enumerate(layers_def):
        spec, _, packed_w, b_q = fold_conv_bn_to_fixed(lname, conv, bn)
        assert spec.weight_shift >= 11, f"{lname} shift={spec.weight_shift} < 11"
        assert spec.max_abs_w <= 32767
        assert spec.acc_utilization_pct < 100.0
        min_shift = min(min_shift, spec.weight_shift)
        max_acc = max(max_acc, spec.acc_utilization_pct)
        w_sym = f"{prefix}_w_{idx}"
        b_sym = f"{prefix}_b_{idx}"
        lines.append(
            f"/* Layer {idx:2d}: {lname} ({spec.in_channels}->{spec.out_channels}, k={spec.kernel}, "
            f"s={spec.stride}, dw={int(spec.depthwise)}, sh={spec.weight_shift}, acc={spec.acc_utilization_pct:.1f}%) */"
        )
        lines.append(_fmt_array(w_sym, "int16_t", packed_w))
        lines.append(_fmt_array(b_sym, "int32_t", b_q))
        lines.append("")
        table_entries.append(
            f"    {{{w_sym}, {b_sym}, {spec.in_channels}u, {spec.out_channels}u, "
            f"{spec.kernel}u, {spec.stride}u, {int(spec.depthwise)}u, {spec.weight_shift}u}}, /* {idx}: {lname} */"
        )

    lines.append(f"static const struct bird_ts_layer {prefix}_layers[{len(table_entries)}] = {{")
    lines.extend(table_entries)
    lines.append("};")
    lines.append("")
    lines.append(f"#endif /* {guard} */")
    lines.append("")

    text = "\n".join(lines).replace("\r\n", "\n")
    assert all(ord(c) < 128 for c in text), "Non-ASCII detected"
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_bytes(text.replace("\n", "\r\n").encode("ascii"))
    print(f"Exported {out_path} ({out_path.stat().st_size:,} B, layers={len(table_entries)}, min_shift={min_shift}, max_acc={max_acc:.2f}%)")


def main() -> None:
    ap = argparse.ArgumentParser(description="Export Bird two-stage Stage 1 & Stage 2 checkpoints to C headers.")
    ap.add_argument("--stage1", type=Path, required=True, help="Stage 1 checkpoint (.pt).")
    ap.add_argument("--stage2", type=Path, required=True, help="Stage 2 checkpoint (.pt).")
    ap.add_argument("--out-dir", type=Path, default=DEFAULT_OUT_DIR, help="Output directory for C weight headers.")
    args = ap.parse_args()

    ck1 = torch.load(args.stage1, map_location="cpu", weights_only=False)
    sd1 = ck1["model"] if isinstance(ck1, dict) and "model" in ck1 else ck1
    deploy1 = not any("rbr_3x3" in k for k in sd1)
    m1 = BirdStage1(deploy=deploy1).eval()
    m1.load_state_dict(sd1, strict=True)
    m1 = FixedBirdStage1Runner(m1, torch.device("cpu")).deployed

    s1_defs = [
        ("stem", m1.stem[0], m1.stem[1]),
        ("p3.0", m1.p3[0][0], m1.p3[0][1]),
        ("p3.1", m1.p3[1][0], m1.p3[1][1]),
        ("p4.0", m1.p4[0][0], m1.p4[0][1]),
        ("p4.1", m1.p4[1][0], m1.p4[1][1]),
        ("p5_down.0", m1.p5_down[0][0], m1.p5_down[0][1]),
        ("p5_down.1", m1.p5_down[1][0], m1.p5_down[1][1]),
        ("p5_ctx.depth", m1.p5_ctx.depth[0], m1.p5_ctx.depth[1]),
        ("p5_ctx.expand", m1.p5_ctx.expand[0], m1.p5_ctx.expand[1]),
        ("p5_ctx.project", m1.p5_ctx.project[0], m1.p5_ctx.project[1]),
        ("p6_dw", m1.p6_dw[0], m1.p6_dw[1]),
        ("p6_exp", m1.p6_exp[0], m1.p6_exp[1]),
        ("p6_mid", m1.p6_mid[0], m1.p6_mid[1]),
        ("p6_prj", m1.p6_prj[0], m1.p6_prj[1]),
        ("fpn_p5_to_p4", m1.fpn_p5_to_p4[0], m1.fpn_p5_to_p4[1]),
        ("fpn_p4_smooth", m1.fpn_p4_smooth[0], m1.fpn_p4_smooth[1]),
        ("fpn_p4_to_p3", m1.fpn_p4_to_p3[0], m1.fpn_p4_to_p3[1]),
        ("fpn_p3_smooth", m1.fpn_p3_smooth[0], m1.fpn_p3_smooth[1]),
        ("head", m1.head, None),
    ]
    _export_stage(
        s1_defs, "bird_ts_s1", "Z72_BIRD_TWOSTAGE_STAGE1_WEIGHTS_H",
        "bird two-stage Stage 1", args.out_dir / "bird_twostage_stage1_weights.h",
    )

    ck2 = torch.load(args.stage2, map_location="cpu", weights_only=False)
    sd2 = ck2["model"] if isinstance(ck2, dict) and "model" in ck2 else ck2
    m2 = BirdStage2().eval()
    m2.load_state_dict(sd2, strict=True)
    m2 = FixedBirdStage2Runner(m2, torch.device("cpu")).deployed

    s2_defs = [
        ("stem", m2.stem[0], m2.stem[1]),
        ("p1.0", m2.p1[0][0], m2.p1[0][1]),
        ("p1.1", m2.p1[1][0], m2.p1[1][1]),
        ("p2.0", m2.p2[0][0], m2.p2[0][1]),
        ("p2.1", m2.p2[1][0], m2.p2[1][1]),
        ("p3_down.0", m2.p3_down[0][0], m2.p3_down[0][1]),
        ("p3_down.1", m2.p3_down[1][0], m2.p3_down[1][1]),
        ("p3_ctx.depth", m2.p3_ctx.depth[0], m2.p3_ctx.depth[1]),
        ("p3_ctx.expand", m2.p3_ctx.expand[0], m2.p3_ctx.expand[1]),
        ("p3_ctx.project", m2.p3_ctx.project[0], m2.p3_ctx.project[1]),
        ("fpn_p3_to_p2", m2.fpn_p3_to_p2[0], m2.fpn_p3_to_p2[1]),
        ("fpn_p2_smooth", m2.fpn_p2_smooth[0], m2.fpn_p2_smooth[1]),
        ("fpn_p2_to_p1", m2.fpn_p2_to_p1[0], m2.fpn_p2_to_p1[1]),
        ("fpn_p1_smooth", m2.fpn_p1_smooth[0], m2.fpn_p1_smooth[1]),
        ("head", m2.head, None),
    ]
    _export_stage(
        s2_defs, "bird_ts_s2", "Z72_BIRD_TWOSTAGE_STAGE2_WEIGHTS_H",
        "bird two-stage Stage 2", args.out_dir / "bird_twostage_stage2_weights.h",
    )


if __name__ == "__main__":
    main()
