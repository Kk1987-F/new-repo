"""P0 参考帧判定（A10/A11）：容差 ±N/255 的差异像素占比。"""
import argparse
import sys

import numpy as np
from PIL import Image


def load_rgb(path: str) -> np.ndarray:
    with Image.open(path) as image:
        return np.asarray(image.convert("RGB")).astype(np.int16)


def main() -> int:
    parser = argparse.ArgumentParser(description="compare two PNGs with a per-channel tolerance")
    parser.add_argument("reference")
    parser.add_argument("candidate")
    parser.add_argument("--tolerance", type=int, default=2, help="per-channel tolerance in 0..255")
    parser.add_argument("--max-ratio", type=float, default=0.005, help="max differing pixel ratio")
    parser.add_argument("--region", type=str, default="", help="x0,y0,x1,y1 (pixels, top-left origin)")
    args = parser.parse_args()

    reference = load_rgb(args.reference)
    candidate = load_rgb(args.candidate)
    if reference.shape != candidate.shape:
        print(f"img_diff: FAIL size mismatch ref={reference.shape} candidate={candidate.shape}")
        return 2

    height, width = reference.shape[:2]
    x0, y0, x1, y1 = 0, 0, width, height
    if args.region:
        try:
            x0, y0, x1, y1 = (int(v) for v in args.region.split(","))
        except ValueError:
            print("img_diff: FAIL bad --region")
            return 2
        x0 = max(0, min(width, x0))
        x1 = max(0, min(width, x1))
        y0 = max(0, min(height, y0))
        y1 = max(0, min(height, y1))
        if x1 <= x0 or y1 <= y0:
            print("img_diff: FAIL empty region")
            return 2

    difference = np.abs(reference - candidate)[y0:y1, x0:x1].max(axis=2)
    differing = int(np.count_nonzero(difference > args.tolerance))
    total = int(difference.size)
    ratio = differing / total if total else 0.0
    print(
        f"img_diff: ref={args.reference} candidate={args.candidate} size={width}x{height} "
        f"region=({x0},{y0})-({x1},{y1}) tolerance=±{args.tolerance} "
        f"diff_pixels={differing}/{total} ratio={ratio:.4%} max_delta={int(difference.max()) if total else 0}"
    )
    if ratio > args.max_ratio:
        print("img_diff: FAIL")
        return 1
    print("img_diff: PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
