#!/usr/bin/env python3
"""Erzeugt res/glove_textures.bin aus Materialscans von Poly Haven (polyhaven.com, Lizenz CC0).

Nur nötig, um die Texturen zu ändern; die fertige Datei liegt im Repository.
Braucht numpy und Pillow:  python tools/make_textures.py <Ordner für Downloads>

Je Material entsteht eine nahtlose Kachel mit 512 x 512 Punkten samt Verkleinerungsstufen:
  Relief (BC5): Neigung x, y        Oberfläche (BC5): Farbschwankung um 0.5, Rauheit
Reihenfolge in der Datei: Relief von Material 0, 1, 2 (je alle Stufen), dann die Oberflächen.
"""
import json
import sys
import urllib.request
from pathlib import Path

import numpy as np
from PIL import Image

SIZE = 512
BLEND = 40
# Name, Farbquelle, Stärke der Farbschwankung, Stärke des Reliefs
MATERIALS = [
    ("knitted_fleece", "Diffuse", 1.0, 1.0),        # Strick: Handrücken, Finger
    ("scuba_suede", "Diffuse", 1.0, 1.0),           # Wildleder: Handfläche
    ("leather_red_02", "Displacement", 0.5, 1.0),   # Narbenleder: Knöchelpolster, Klettlasche
]
root = Path(__file__).resolve().parent.parent
cache = Path(sys.argv[1] if len(sys.argv) > 1 else "textur-downloads")
cache.mkdir(parents=True, exist_ok=True)


def load(name, channel):
    path = cache / f"{name}_{channel}.png"
    if not path.exists():
        files = cache / f"{name}.json"
        if not files.exists():
            request = urllib.request.Request(f"https://api.polyhaven.com/files/{name}", headers={"User-Agent": "make_textures"})
            files.write_bytes(urllib.request.urlopen(request).read())
        url = json.loads(files.read_text())[channel]["2k"]["png"]["url"]
        request = urllib.request.Request(url, headers={"User-Agent": "make_textures"})
        path.write_bytes(urllib.request.urlopen(request).read())
    image = np.asarray(Image.open(path)).astype(np.float32)
    return image / (65535.0 if image.max() > 255 else 255.0)


def best_cut(reference, axis):
    """Ausschnitt (Start, Länge), dessen Ränder am besten zueinander passen, damit Maschen durchlaufen."""
    data = np.moveaxis(reference, axis, 0)
    best = (1e9, 0, SIZE)
    for start in range(100, 900, 9):
        a = data[start:start + BLEND]
        for length in range(SIZE - 40, SIZE + 41):
            error = float(np.mean((a - data[start + length:start + length + BLEND]) ** 2))
            best = min(best, (error, start, length))
    return best[1], best[2]


def tile(image, cut_y, cut_x):
    """Schneidet aus und blendet den Überstand hinter dem Ende weich in den Anfang."""
    for axis, (start, length) in ((0, cut_y), (1, cut_x)):
        data = np.moveaxis(image, axis, 0)
        out = data[start:start + length].copy()
        ramp = (np.arange(BLEND, dtype=np.float32) + 0.5) / BLEND
        ramp = (ramp * ramp * (3 - 2 * ramp)).reshape(-1, *([1] * (data.ndim - 1)))
        out[:BLEND] = out[:BLEND] * ramp + data[start + length:start + length + BLEND] * (1 - ramp)
        image = np.moveaxis(out, 0, axis)
    return image


def resize(image, size):
    planes = [np.asarray(Image.fromarray(p).resize((size, size), Image.Resampling.LANCZOS)) for p in np.moveaxis(image, 2, 0)]
    return np.stack(planes, 2)


def bc4(plane):
    """Ein Kanal (0..1) -> BC4-Blöcke mit acht Zwischenstufen."""
    size = plane.shape[0]
    if size < 4:
        plane = np.tile(plane, (4 // size, 4 // size))
        size = 4
    v = np.clip(np.round(plane * 255), 0, 255).astype(np.int32)
    blocks = v.reshape(size // 4, 4, size // 4, 4).swapaxes(1, 2).reshape(-1, 16)
    hi, lo = blocks.max(1), blocks.min(1)
    flat = hi == lo
    span = np.where(flat, 1, hi - lo)
    step = np.clip(np.round((hi[:, None] - blocks) * 7 / span[:, None]), 0, 7).astype(np.int64)  # 0 = hi ... 7 = lo
    index = np.where(step == 0, 0, np.where(step == 7, 1, step + 1))
    index[flat] = 0
    bits = (index << (3 * np.arange(16, dtype=np.int64))).sum(1).astype(np.uint64)
    out = np.zeros((len(blocks), 8), np.uint8)
    out[:, 0], out[:, 1] = hi, lo
    for i in range(6):
        out[:, 2 + i] = (bits >> np.uint64(8 * i)) & np.uint64(255)
    return out


def bc5(pair):
    return np.concatenate([bc4(pair[:, :, 0]), bc4(pair[:, :, 1])], 1).tobytes()


def mip_chain(pair):
    data = b""
    while True:
        data += bc5(pair)
        size = pair.shape[0]
        if size == 1:
            return data
        pair = pair.reshape(size // 2, 2, size // 2, 2, 2).mean((1, 3))


relief, surface = b"", b""
sheet = []
for name, color_channel, color_strength, relief_strength in MATERIALS:
    color = load(name, color_channel)
    if color.ndim == 3:
        color = color[:, :, :3] @ np.array([0.2126, 0.7152, 0.0722], np.float32)
    normal = load(name, "nor_dx")[:, :, :2] * 2 - 1
    rough = load(name, "Rough")
    rough = rough[:, :, 0] if rough.ndim == 3 else rough
    occlusion = load(name, "AO")
    occlusion = occlusion[:, :, 0] if occlusion.ndim == 3 else occlusion

    # Die Scans eines Materials weichen teils um eine Zeile voneinander ab.
    h, w = (min(m.shape[i] for m in (color, normal, rough, occlusion)) for i in (0, 1))
    color, normal, rough, occlusion = (m[:h, :w] for m in (color, normal, rough, occlusion))

    both = np.dstack([color / color.std(), normal / normal.std()]).astype(np.float32)
    cut_y, cut_x = best_cut(both, 0), best_cut(both, 1)
    color = color * occlusion
    color = (color / color.mean() - 1) * color_strength            # relative Schwankung
    stack = np.dstack([normal * relief_strength, color, rough]).astype(np.float32)
    stack = resize(tile(stack, cut_y, cut_x), SIZE)
    stack[:, :, 2] -= stack[:, :, 2].mean()                         # Farbton kommt später aus dem Shader
    stack[:, :, :2] -= stack[:, :, :2].mean((0, 1))
    pair_a = np.clip(stack[:, :, :2] * 0.5 + 0.5, 0, 1)
    pair_b = np.clip(np.dstack([stack[:, :, 2] * 0.5 + 0.5, stack[:, :, 3]]), 0, 1)
    relief += mip_chain(pair_a)
    surface += mip_chain(pair_b)
    print(f"{name}: Ausschnitt y {cut_y}, x {cut_x}, Farbschwankung {stack[:, :, 2].std():.3f}, "
          f"Relief {stack[:, :, :2].std():.3f}, Rauheit {stack[:, :, 3].mean():.2f}")
    sheet.append(np.tile(np.dstack([pair_a, pair_b[:, :, :1]]), (2, 2, 1)))

(root / "res" / "glove_textures.bin").write_bytes(relief + surface)
Image.fromarray((np.concatenate(sheet, 1) * 255).astype(np.uint8)).save(cache / "kontrolle.png")
print(f"{len(relief + surface)} Bytes")
