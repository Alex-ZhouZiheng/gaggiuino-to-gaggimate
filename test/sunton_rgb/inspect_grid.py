"""Flag transient changes in a fixed-camera recording of the static bench grid."""
import argparse
import sys

import cv2
import numpy as np


def difference(reference, frame):
    # A full-frame mean can miss a torn strip. Measure the strongest band of
    # changed pixels as well as mean luminance and the whole-screen difference.
    delta = cv2.absdiff(reference, frame)
    rows = (delta > 32).mean(axis=1)
    band = np.convolve(rows, np.ones(8) / 8, "valid")
    y = int(band.argmax())
    return float(band[y]), y, abs(float(frame.mean()) - float(reference.mean())), float(rows.mean())


def suspect(metrics):
    band, _, light, area = metrics
    return band >= 0.02 or light >= 6 or area >= 0.01


def self_test():
    y, x = np.indices((480, 800))
    ref = np.where((x % 40 < 2) | (y % 40 < 2), 255, np.where(x < 400, 29, 76)).astype(np.uint8)
    noise = np.random.default_rng(18).integers(-4, 5, size=ref.shape)
    steady = np.clip(ref + noise, 0, 255).astype(np.uint8)
    assert not suspect(difference(ref, steady))
    for offset in (-40, -1, 1, 40):
        shifted = np.roll(ref, offset, axis=1)
        assert suspect(difference(ref, shifted))
        strip = ref.copy()
        strip[237:245] = shifted[237:245]
        assert suspect(difference(ref, strip))
    for level in (0, 0.7, 1.3):
        assert suspect(difference(ref, np.clip(ref * level, 0, 255).astype(np.uint8)))
    print("PASS synthetic grid: stable noise, 1/40 px shifts, 8-row tears and brightness steps")


def inspect(args):
    video = cv2.VideoCapture(args.video)
    fps = video.get(cv2.CAP_PROP_FPS)
    if not video.isOpened() or not np.isfinite(fps) or fps <= 0:
        raise ValueError("Cannot decode recording or determine timebase")
    frames = hits = 0
    reference = None
    while True:
        ok, image = video.read()
        if not ok:
            break
        t = frames / fps
        frames += 1
        if t < args.start:
            continue
        if t >= args.end:
            break
        x, y, w, h = args.roi or (0, 0, image.shape[1], image.shape[0])
        if min(x, y) < 0 or w < 800 or h < 480 or x + w > image.shape[1] or y + h > image.shape[0]:
            raise ValueError("Select the complete panel at 800x480 or better")
        gray = cv2.cvtColor(image[y:y+h, x:x+w], cv2.COLOR_BGR2GRAY)
        frame = cv2.resize(gray, (800, 480), interpolation=cv2.INTER_AREA)
        if reference is None:
            if frame.std() < 15 or np.mean(np.abs(np.diff(frame.astype(float), axis=1)) > 32) < 0.015:
                raise ValueError("Reference lacks grid contrast. Check crop, exposure, focus and start time")
            reference = frame
        metrics = difference(reference, frame)
        if suspect(metrics):
            hits += 1
            band, row, light, area = metrics
            print(f"frame={frames-1} t={t:.4f}s row={row} band={band:.1%} area={area:.1%} luma_change={light:.1f}")
    video.release()
    if reference is None or frames / fps < args.end or args.end - args.start < 1:
        raise ValueError("Recording does not cover the requested interval of at least one second")
    print(f"Flagged {hits} frames at {fps:.2f} playback fps. Review video and UART together.")
    return int(hits > 0)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("video", nargs="?")
    parser.add_argument("--roi", nargs=4, type=int, metavar=("X", "Y", "W", "H"))
    parser.add_argument("--start", type=float, default=0)
    parser.add_argument("--end", type=float)
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    if args.self_test:
        self_test()
    elif not args.video or args.end is None or not 0 <= args.start < args.end:
        parser.error("Pass VIDEO --start SECONDS --end SECONDS or --self-test")
    else:
        sys.exit(inspect(args))
