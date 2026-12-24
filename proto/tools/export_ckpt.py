"""専用認識器の重み（PyTorchの state_dict）を、C++の学習ツール（core/trainer）が読む形式に書き出す。

    python tools/export_ckpt.py <入力.pt> <出力.ckpt> [照合するONNX]

学習ツールは、この重みを出発点にして学習し直す（設計書 6.4、9.5）。
ONNXは書き出すときに正規化層が畳み込みにたたみ込まれるので、ONNXからは学習を再開できない。

形式（リトルエンディアン）:
    "SKCK1\n"
    テンソルごとに: 名前の長さ(u32) 名前(UTF-8) 次元数(u32) 各次元(i64) 値(float32)
整数のテンソル（num_batches_tracked）は書かない。
"""
from __future__ import annotations

import struct
import sys

import numpy as np
import torch


def main() -> None:
    src, dst = sys.argv[1], sys.argv[2]
    sd = torch.load(src, map_location="cpu")
    with open(dst, "wb") as f:
        f.write(b"SKCK1\n")
        for name, t in sd.items():
            if not t.is_floating_point():
                continue
            a = t.numpy().astype("<f4")
            nb = name.encode("utf-8")
            f.write(struct.pack("<I", len(nb)) + nb + struct.pack("<I", a.ndim) + struct.pack(f"<{a.ndim}q", *a.shape))
            f.write(a.tobytes())
            print(f"{name:40s} {tuple(a.shape)}")
    if len(sys.argv) > 3:
        import onnx
        from onnx import numpy_helper
        m = onnx.load(sys.argv[3])
        print("--- ONNX initializers")
        for i in m.graph.initializer:
            a = numpy_helper.to_array(i)
            print(f"{i.name:40s} {a.shape} {a.dtype} raw={len(i.raw_data)}")
        print("--- nodes")
        for n in m.graph.node:
            print(n.op_type, list(n.input), "->", list(n.output), {a.name: (a.ints or a.i) for a in n.attribute})
        print("meta", {p.key: p.value for p in m.metadata_props}, "opset", [o.version for o in m.opset_import], "ir", m.ir_version)
        # たたみ込んだ重みがONNXと一致するか（どの .pt がこのONNXの元かの確認）
        eps = 1e-5
        init = {i.name: numpy_helper.to_array(i) for i in m.graph.initializer}
        convs = [n for n in m.graph.node if n.op_type == "Conv"]
        w0 = sd["features.0.0.weight"].numpy()
        g, b, mu, var = (sd[f"features.0.1.{k}"].numpy() for k in ("weight", "bias", "running_mean", "running_var"))
        s = g / np.sqrt(var + eps)
        fw = w0 * s[:, None, None, None]
        ow = init[convs[0].input[1]]
        print("最初の畳み込みの差（たたみ込み後）:", float(np.abs(fw - ow).max()), "bias:", float(np.abs((b - mu * s) - init[convs[0].input[2]]).max()))


if __name__ == "__main__":
    main()
