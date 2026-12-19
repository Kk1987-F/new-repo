"""P2 gate C3：参考帧 SSIM + 过曝像素比例差（GL vs Vulkan）。

判据（DESIGN_PLAN_v2 §6.3）：
- 全局 SSIM >= 0.995；
- 过曝（任一通道 >= 254）像素比例差 <= 0.2%。

SSIM 用 Pillow 的高斯模糊实现标准公式（11x11 近似窗），不依赖 scipy。
"""
import argparse
import sys

import numpy as np
from PIL import Image, ImageFilter


def load_gray(path: str) -> np.ndarray:
    with Image.open(path) as image:
        rgb = image.convert("RGB")
        return np.asarray(rgb).astype(np.float64)


def gaussian(array: np.ndarray) -> np.ndarray:
    # Pillow 只处理 8bit/32bit 单通道；用 float 转成 L 模式会损失精度，
    # 因此这里用可分离的均匀盒式滤波（积分图）近似 SSIM 的局部均值。
    height, width = array.shape
    radius = 5
    padded = np.pad(array, radius, mode="reflect")
    integral = padded.cumsum(axis=0).cumsum(axis=1)
    integral = np.pad(integral, ((1, 0), (1, 0)), mode="constant")
    window = 2 * radius + 1

    def window_sum(y0: int, x0: int) -> np.ndarray:
        y1 = y0 + window
        x1 = x0 + window
        return (integral[y1:y1 + height, x1:x1 + width]
                - integral[y0:y0 + height, x1:x1 + width]
                - integral[y1:y1 + height, x0:x0 + width]
                + integral[y0:y0 + height, x0:x0 + width])

    return window_sum(0, 0) / float(window * window)


def ssim(reference: np.ndarray, candidate: np.ndarray) -> float:
    x = reference.mean(axis=2)
    y = candidate.mean(axis=2)
    mu_x = gaussian(x)
    mu_y = gaussian(y)
    sigma_x = gaussian(x * x) - mu_x * mu_x
    sigma_y = gaussian(y * y) - mu_y * mu_y
    sigma_xy = gaussian(x * y) - mu_x * mu_y
    c1 = (0.01 * 255.0) ** 2
    c2 = (0.03 * 255.0) ** 2
    numerator = (2.0 * mu_x * mu_y + c1) * (2.0 * sigma_xy + c2)
    denominator = (mu_x * mu_x + mu_y * mu_y + c1) * (sigma_x + sigma_y + c2)
    return float(np.mean(numerator / denominator))


def saturated_ratio(rgb: np.ndarray, threshold: int) -> float:
    saturated = np.count_nonzero(rgb.max(axis=2) >= threshold)
    return saturated / float(rgb.shape[0] * rgb.shape[1])


def underexposed_ratio(rgb: np.ndarray, threshold: int) -> float:
    dark = np.count_nonzero(rgb.max(axis=2) <= threshold)
    return dark / float(rgb.shape[0] * rgb.shape[1])


def main() -> int:
    parser = argparse.ArgumentParser(description="C3: SSIM + saturated-pixel ratio difference")
    parser.add_argument("reference")
    parser.add_argument("candidate")
    parser.add_argument("--ssim-min", type=float, default=0.995)
    parser.add_argument("--saturated-delta-max", type=float, default=0.002)
    parser.add_argument("--threshold", type=int, default=254)
    parser.add_argument("--dark-threshold", type=int, default=1)
    args = parser.parse_args()

    reference = load_gray(args.reference)
    candidate = load_gray(args.candidate)
    if reference.shape != candidate.shape:
        print(f"img_compare: FAIL size mismatch {reference.shape} vs {candidate.shape}")
        return 2

    score = ssim(reference, candidate)
    ref_ratio = saturated_ratio(reference, args.threshold)
    cand_ratio = saturated_ratio(candidate, args.threshold)
    delta = abs(ref_ratio - cand_ratio)
    ref_dark = underexposed_ratio(reference, args.dark_threshold)
    cand_dark = underexposed_ratio(candidate, args.dark_threshold)
    dark_delta = abs(ref_dark - cand_dark)
    max_delta = float(np.abs(reference - candidate).max())

    print(
        f"img_compare: ref={args.reference} candidate={args.candidate} "
        f"size={reference.shape[1]}x{reference.shape[0]} "
        f"ssim={score:.6f} (min {args.ssim_min}) "
        f"saturated ref={ref_ratio:.4%} cand={cand_ratio:.4%} delta={delta:.4%} "
        f"underexposed ref={ref_dark:.4%} cand={cand_dark:.4%} delta={dark_delta:.4%} "
        f"(max {args.saturated_delta_max:.4%}) max_channel_delta={max_delta:.0f}"
    )
    if score < args.ssim_min:
        print("img_compare: FAIL (ssim)")
        return 1
    if delta > args.saturated_delta_max or dark_delta > args.saturated_delta_max:
        print("img_compare: FAIL (over/under-exposed ratio)")
        return 1
    print("img_compare: PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
