#!/usr/bin/env python3
"""Generates the seamless GUI textures in ui/tex/ (brushed dark metal, dark wood). Deterministic.
Usage: python3 tools/gen_textures.py   (needs numpy and Pillow)"""
import os
import numpy as np
from PIL import Image

OUT = os.path.join(os.path.dirname(__file__), '..', 'ui', 'tex')
rng = np.random.default_rng(51)


def filtered_noise(h, w, sx, sy):
    """Periodic (tileable) noise: white noise low-passed with an anisotropic Gaussian in the frequency domain."""
    n = rng.standard_normal((h, w))
    fy = np.fft.fftfreq(h)[:, None]
    fx = np.fft.fftfreq(w)[None, :]
    g = np.exp(-((fx * sx) ** 2 + (fy * sy) ** 2))
    x = np.real(np.fft.ifft2(np.fft.fft2(n) * g))
    return (x - x.mean()) / x.std()


def brushed_metal():
    h, w = 512, 512
    streak = filtered_noise(h, w, 2.0, 260.0)          # long vertical brush lines, like a Eurorack panel
    fine = filtered_noise(h, w, 0.6, 30.0)
    blot = filtered_noise(h, w, 40.0, 40.0)            # faint large-scale unevenness
    v = 0.115 + 0.012 * streak + 0.006 * fine + 0.006 * blot
    rgb = np.stack([v * 1.0, v * 1.02, v * 1.07], -1)  # cool, very dark aluminium
    Image.fromarray(np.clip(rgb * 255, 0, 255).astype(np.uint8)).save(os.path.join(OUT, 'metal.jpg'), quality=88)


def dark_wood():
    h, w = 1024, 160                                    # tall side cheeks: grain runs vertically
    y = np.arange(h)[:, None] / h
    x = np.arange(w)[None, :] / w
    warp = filtered_noise(h, w, 60.0, 260.0) * 0.05
    rings = np.sin(2 * np.pi * (x * 7.0 + warp * 12 + 0.25 * np.sin(2 * np.pi * y * 1))) ** 3
    grain = filtered_noise(h, w, 0.8, 90.0)            # fine vertical fibres
    pores = filtered_noise(h, w, 0.5, 6.0)
    t = 0.5 + 0.26 * rings + 0.11 * grain + 0.05 * pores
    t = np.clip(t, 0, 1)
    dark = np.array([0.105, 0.064, 0.042])              # dark walnut
    light = np.array([0.275, 0.170, 0.105])
    rgb = dark + (light - dark) * t[..., None]
    Image.fromarray(np.clip(rgb * 255, 0, 255).astype(np.uint8)).save(os.path.join(OUT, 'wood.jpg'), quality=86)


if __name__ == '__main__':
    os.makedirs(OUT, exist_ok=True)
    brushed_metal()
    dark_wood()
    print('wrote', os.listdir(OUT))
