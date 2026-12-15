"""Build a stereo loop from swell, breaking wave and wash envelopes."""

import array
import math
import random
import sys
import wave
from pathlib import Path


RATE = 32000
PERIOD = 5.33
SECONDS = PERIOD * 4


def envelope(time, offset, duration):
    age = (time + offset) % PERIOD
    return (1.0 - math.exp(-age * 6)) * math.exp(-age / duration) * min(1.0, PERIOD - age)


class Water:
    def __init__(self, seed):
        self.rng = random.Random(seed)
        self.roll = self.low = self.mid = self.high = self.bottom = 0.0

    def sample(self, surf, wash, wind):
        v = self.rng.uniform(-1, 1)
        self.high += .66 * (v - self.high)
        self.mid += .17 * (v - self.mid)
        self.low += .046 * (v - self.low)
        self.roll += .019 * (v - self.roll)
        self.bottom += .006 * (v - self.bottom)
        return ((self.roll - self.bottom) * (1.1 + 1.72 * surf + 1.1 * wind)
                + (self.low - self.roll) * (.56 + .8 * surf)
                + (self.mid - self.low) * (.128 + .36 * surf + .28 * wash)
                + (self.high - self.mid) * (.023 + .144 * wash + .086 * surf))


def build(destination):
    stereo = array.array("h")
    common, left, right = Water(9), Water(1882), Water(7231)
    samples = round(SECONDS * RATE)
    for i in range(samples):
        t = i / RATE
        phase = t * math.tau / SECONDS
        wind = .45 + .21 * math.sin(phase) + .16 * math.cos(3 * phase + 1.23)
        surf = envelope(t, 1.31, 1.37) * (.97 + .14 * math.sin(phase))
        wash = envelope(t, .57, 1.77) * (1. - .18 * math.sin(3 * phase))
        shared = .62 * common.sample(surf, wash, wind)
        taper = min(1., i / 320., (samples - 1 - i) / 320.)
        for side, stream in ((-1., left), (1., right)):
            crest = envelope(t, 1.31 + side * .24 + .17 * math.sin(phase), 1.15)
            drift = envelope(t, .39 - side * .24, 1.67)
            value = shared + .79 * stream.sample(crest, drift, wind)
            stereo.append(int(25200 * math.tanh(value * 1.46) * taper))
    if sys.byteorder != "little":
        stereo.byteswap()
    with wave.open(str(destination), "wb") as f:
        f.setparams((2, 2, RATE, samples, "NONE", ""))
        f.writeframes(stereo.tobytes())


if __name__ == "__main__":
    build(Path(__file__).resolve().parents[1] / "Assets" / "HaeundaeSurf.wav")
