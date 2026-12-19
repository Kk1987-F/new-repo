"""P1 gate B5：统计过曝（任一通道 >= 阈值）像素占比。"""
import argparse
import sys

import numpy as np
from PIL import Image


def main() -> int:
    parser = argparse.ArgumentParser(description="measure saturated pixel ratio")
    parser.add_argument("image")
    parser.add_argument("--threshold", type=int, default=254)
    parser.add_argument("--max-ratio", type=float, default=None)
    parser.add_argument("--min-ratio", type=float, default=None)
    args = parser.parse_args()

    with Image.open(args.image) as image:
        rgb = np.asarray(image.convert("RGB"))
    saturated = np.count_nonzero(rgb.max(axis=2) >= args.threshold)
    total = rgb.shape[0] * rgb.shape[1]
    ratio = saturated / total if total else 0.0
    print(
        f"img_stats: {args.image} size={rgb.shape[1]}x{rgb.shape[0]} threshold={args.threshold} "
        f"saturated={saturated}/{total} ratio={ratio:.4%}"
    )
    if args.max_ratio is not None and ratio > args.max_ratio:
        print("img_stats: FAIL (ratio > max)")
        return 1
    if args.min_ratio is not None and ratio < args.min_ratio:
        print("img_stats: FAIL (ratio < min)")
        return 1
    print("img_stats: PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
