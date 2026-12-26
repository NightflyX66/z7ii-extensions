# SPDX-License-Identifier: MIT
"""Export a trained AircraftS4Dual checkpoint to extensions/plugins/aircraft_af/aircraft_weights.h."""

from __future__ import annotations

import argparse
from pathlib import Path

import numpy as np
import torch

from model import (
    EXT_P3_LUT,
    EXT_P4_LUT,
    SIG_Q7_LUT,
    AircraftS4Dual,
    FixedAircraftRunner,
)
from q9_ops import format_c_array, reorder_weights

REPO_ROOT = Path(__file__).resolve().parents[2]
DEFAULT_OUT = REPO_ROOT / "extensions/plugins/aircraft_af/aircraft_weights.h"

ORDERED_LAYERS = [
    ("stem",           "stem",           False, 1),
    ("s4_dw",          "s4_dw",          True,  1),
    ("p3.0",           "p3_0",           True,  2),
    ("p3.1",           "p3_1",           False, 1),
    ("p4.0",           "p4_0",           True,  2),
    ("p4.1",           "p4_1",           False, 1),
    ("p4_ctx.depth",   "p4_ctx_depth",   True,  1),
    ("p4_ctx.expand",  "p4_ctx_expand",  False, 1),
    ("p4_ctx.project", "p4_ctx_project", False, 1),
    ("p5_down.0",      "p5_down_0",      True,  2),
    ("p5_down.1",      "p5_down_1",      False, 1),
    ("p5_ctx.depth",   "p5_ctx_depth",   True,  1),
    ("p5_ctx.expand",  "p5_ctx_expand",  False, 1),
    ("p5_ctx.project", "p5_ctx_project", False, 1),
    ("p6_dw",          "p6_dw",          True,  2),
    ("p6_exp",         "p6_exp",         False, 1),
    ("p6_mid",         "p6_mid",         False, 1),
    ("p6_prj",         "p6_prj",         False, 1),
    ("fpn_p5_to_p4",   "fpn_p5_to_p4",   False, 1),
    ("fpn_p4_smooth",  "fpn_p4_smooth",  True,  1),
    ("head_p4",        "head_p4",        False, 1),
    ("fpn_p4_to_p3",   "fpn_p4_to_p3",   False, 1),
    ("fpn_p3_smooth",  "fpn_p3_smooth",  True,  1),
    ("head",           "head_p3",        False, 1),
]


def export_header(ckpt_path: Path, out_path: Path, gate_q9: int | None, p4_off_q9: int | None) -> None:
    ckpt = torch.load(ckpt_path, map_location="cpu", weights_only=False)
    gate = int(ckpt["gate"]) if gate_q9 is None else int(gate_q9)
    p4_off = int(ckpt["p4_off"]) if p4_off_q9 is None else int(p4_off_q9)

    model = AircraftS4Dual(
        s4_ch=int(ckpt.get("s4_ch", 12)),
        p3_ch=int(ckpt.get("p3_ch", 24)),
        p6_ch=int(ckpt.get("p6_ch", 96)),
        use_p4_ctx=bool(ckpt.get("use_p4_ctx", True)),
        deploy=bool(ckpt.get("deployed", False)),
    )
    model.load_state_dict(ckpt["model"], strict=True)
    model.eval()
    runner = FixedAircraftRunner(model, torch.device("cpu"), p4_off=p4_off)
    audit = runner.audit

    assert audit["all_safe"], f"Overflow audit failed: {audit}"
    assert audit["min_weight_shift"] >= 11, f"min_weight_shift < 11: {audit['min_weight_shift']}"
    assert audit["max_abs_w"] <= 32767, f"max_abs_w > 32767: {audit['max_abs_w']}"
    assert audit["max_acc_utilization_pct"] < 100.0

    chunks = [
        "/* SPDX-License-Identifier: MIT */",
        "#ifndef Z72_AIRCRAFT_WEIGHTS_H",
        "#define Z72_AIRCRAFT_WEIGHTS_H",
        "",
        "#include <stdint.h>",
        '#include "../bird_af/bird_twostage_conv.h"',
        "",
        "enum {",
        f"    AIRCRAFT_GATE_Q9 = {gate},",
        f"    AIRCRAFT_P4_OFF_Q9 = {p4_off},",
        f"    AIRCRAFT_LAYER_COUNT = {len(ORDERED_LAYERS)}",
        "};",
        "",
        format_c_array("uint8_t", "aircraft_sig_q7_lut", SIG_Q7_LUT, cols=16),
        "",
        format_c_array("uint16_t", "aircraft_ext_p3_lut", EXT_P3_LUT, cols=16),
        "",
        format_c_array("uint16_t", "aircraft_ext_p4_lut", EXT_P4_LUT, cols=16),
        "",
    ]

    table_rows = []
    for idx, (key, cname, is_dw, stride) in enumerate(ORDERED_LAYERS):
        fl = runner.layers[key]
        w_raw = fl.w_f64.detach().cpu().numpy()
        b_raw = fl.b_f64.detach().cpu().numpy()
        assert np.max(np.abs(w_raw - np.round(w_raw))) == 0.0
        assert np.max(np.abs(b_raw - np.round(b_raw))) == 0.0
        w_np = np.round(w_raw).astype(np.int64)
        b_np = np.round(b_raw).astype(np.int64)
        shift = int(fl.shift)
        assert shift >= 11, f"{key} shift={shift} < 11"
        assert int(np.abs(w_np).max()) <= 32767
        acc_bound = int(np.abs(w_np).reshape(w_np.shape[0], -1).sum(axis=1).max()) * 8192 + int(np.abs(b_np).max())
        acc_limit = (1 << 31) - 1 - (1 << (shift - 1))
        assert acc_bound < acc_limit, f"{key} accumulator overflow: {acc_bound} >= {acc_limit}"

        out_ch = int(w_np.shape[0])
        in_ch = out_ch if is_dw else int(w_np.shape[1])
        k = 3 if is_dw else 1
        if is_dw:
            assert in_ch <= 48 and in_ch % 2 == 0 and stride in (1, 2)
        else:
            assert in_ch % 4 == 0 and out_ch % 4 == 0 and stride == 1

        packed = reorder_weights(w_np, is_dw).astype(np.int16)
        b_i32 = b_np.astype(np.int32)
        w_sym = f"aircraft_w_{idx}"
        b_sym = f"aircraft_b_{idx}"
        chunks.append(format_c_array("int16_t", w_sym, packed, cols=16))
        chunks.append(format_c_array("int32_t", b_sym, b_i32, cols=8))
        chunks.append("")
        table_rows.append(
            f"    {{{w_sym}, {b_sym}, {in_ch}u, {out_ch}u, {k}u, {stride}u, {1 if is_dw else 0}u, {shift}u}}, /* {cname} */"
        )

    chunks.append("static const struct bird_ts_layer aircraft_layers[AIRCRAFT_LAYER_COUNT] = {")
    chunks.extend(table_rows)
    chunks.append("};")
    chunks.append("")
    chunks.append("#endif /* Z72_AIRCRAFT_WEIGHTS_H */")
    chunks.append("")

    text = "\n".join(chunks).replace("\r\n", "\n")
    assert all(ord(c) < 128 for c in text), "Non-ASCII detected"
    for li, line in enumerate(text.split("\n"), 1):
        assert not line.endswith(" ") and not line.endswith("\t"), f"Trailing whitespace on line {li}"
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_bytes(text.replace("\n", "\r\n").encode("ascii"))
    print(
        f"Exported {out_path} ({out_path.stat().st_size:,} B, layers={audit['num_layers']}, "
        f"min_shift={audit['min_weight_shift']}, max|w|={audit['max_abs_w']}, "
        f"max_acc={audit['max_acc_utilization_pct']:.2f}%, gate={gate}, p4_off={p4_off})"
    )


def main() -> None:
    ap = argparse.ArgumentParser(description="Export AircraftS4Dual checkpoint to C header.")
    ap.add_argument("--ckpt", type=Path, required=True, help="Trained checkpoint (.pt).")
    ap.add_argument("--out", type=Path, default=DEFAULT_OUT, help="Output C header path.")
    ap.add_argument("--gate", type=int, default=None, help="Override AIRCRAFT_GATE_Q9.")
    ap.add_argument("--p4-off", type=int, default=None, help="Override AIRCRAFT_P4_OFF_Q9.")
    args = ap.parse_args()
    export_header(args.ckpt, args.out, args.gate, args.p4_off)


if __name__ == "__main__":
    main()
