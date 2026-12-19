import io
import statistics
import subprocess
import time

from PIL import Image

def delta(value, stamp):
    return (value - stamp + 2**31) % 2**32 - 2**31

samples = []
for _ in range(13):
    start = time.monotonic_ns() // 1_000_000
    data = subprocess.check_output(["adb", "exec-out", "screencap", "-p"], timeout=3)
    finish = time.monotonic_ns() // 1_000_000
    image = Image.open(io.BytesIO(data)).convert("L")
    if image.size == (2000, 1200):
        value = 0
        for index in range(40):
            value = (value << 1) | (image.getpixel((94 + index * 32, 96)) >= 128)
        if value >> 32 == 0xA5:
            stamp = value & 0xFFFFFFFF
            low, high = delta(start, stamp), delta(finish, stamp)
            if 0 <= high < 10000:
                samples.append((low, high, stamp))
                print(f"Tablet sample: age between {max(0, low)} and {high} ms, "
                      f"ADB capture window {finish-start} ms, stamp {stamp}", flush=True)
    time.sleep(.38)
if not samples:
    raise RuntimeError("No matching timestamp marker in tablet screenshots")
print(f"Tablet marker age: n={len(samples)}, median lower="
      f"{statistics.median(max(0, sample[0]) for sample in samples):g} ms, median upper="
      f"{statistics.median(sample[1] for sample in samples):g} ms; "
      f"distinct sampled timestamps={len(set(sample[2] for sample in samples))}")
