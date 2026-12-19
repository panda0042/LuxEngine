from pathlib import Path
import wave
import numpy as np
from scipy import signal

root = Path(__file__).resolve().parent / 'Audio'
root.mkdir(exist_ok=True)
rate = 44100
rng = np.random.default_rng(717)
tau = 2 * np.pi


def score(seconds):
    return np.zeros((int(rate * seconds), 2))


def note(track, onset, pitch, length, volume, pan, instrument='harp'):
    t = np.arange(round(rate * length)) / rate
    f = 440 * 2 ** ((pitch - 69) / 12)
    phase = tau * f * t
    if instrument == 'string':
        vibrato = np.sin(tau * t * 4.82) * .067
        tone = np.zeros_like(t)
        for detune in (-.002, 0, .0026):
            for k, amp in enumerate((.88, .36, .22, .09, .066, .044, .028), 1):
                tone += amp * np.sin(k * (phase * (1 + detune) + vibrato) + rng.uniform(0, tau))
        tone *= .45 * np.sin(np.pi * t / length) ** 1.28
    elif instrument == 'bell':
        tone = np.zeros_like(t)
        for ratio, amp, decay in [(1, .85, .67), (2.004, .32, 1.7), (2.702, .17, 2.4),
                                  (4.055, .105, 3.1), (5.35, .065, 4.), (7.97, .027, 6.)]:
            tone += amp * np.sin(phase * ratio) * np.exp(-t * decay)
        tone *= 1 - np.exp(-t * 240)
    else:
        tone = np.zeros_like(t)
        for k, amp in enumerate((1, .46, .16, .092, .074, .037), 1):
            tone += amp * np.sin(phase * k * (1 + .00012 * k * k)) * np.exp(-t * (.89 + .63*k))
        tone *= 1 - np.exp(-t * 140)
    tone *= np.clip((length - t) * 6, 0, 1) * volume
    idx = (round(onset * rate) + np.arange(t.size)) % len(track)
    track[idx] += tone[:, None] * np.sqrt([1-pan, 1+pan])


def ambience(track, amount):
    t = np.arange(len(track)) / rate
    for ch in range(2):
        noise = rng.standard_normal(t.size)
        wind = signal.sosfilt(signal.butter(2, (160, 1350), fs=rate, btype='bandpass', output='sos'), noise)
        track[:, ch] += wind * amount * (.85 + .26 * np.sin(tau*t/8+ch)) * np.clip(np.minimum(t, t[-1]-t)*2, 0, 1)


def write(track, name):
    for channel in range(2):
        t = np.arange(rate*3) / rate
        ir = rng.standard_normal(t.size) * np.exp(-2.36*t) * (1-np.exp(-35*t))
        ir = signal.sosfilt(signal.butter(2, 5400, fs=rate, output='sos'), ir)
        ir /= np.linalg.norm(ir)
        wet = signal.fftconvolve(track[:, channel], ir)
        track[:, channel] += .41 * wet[:len(track)]
        track[:len(wet)-len(track), channel] += .41 * wet[len(track):]
    stereo = np.tanh(track * (1.32 / np.abs(track).max()))
    with wave.open(str(root/name), 'wb') as wav:
        wav.setparams((2, 2, rate, 0, 'NONE', ''))
        wav.writeframes((stereo*30000).astype('<i2').tobytes())


music = score(24)
progression = [(38,45,53,57,64), (34,41,50,57,60), (36,43,52,55,62), (33,40,48,55,60),
               (34,41,50,53,57), (36,43,50,55,64), (38,45,53,57,65), (33,45,52,55,62)]
for i, chord in enumerate(progression):
    for j, pitch in enumerate(chord):
        note(music, 3*i-.92+j*.06, pitch, 5.1, [.138,.094,.071,.063,.045][j],
             [-.05,.15,-.35,.36,-.27][j], 'string')
    for j, key in enumerate((0,2,3,4,3,2,4,3)):
        note(music, 3*i+j*.375, chord[key]+(12 if key==0 else 0), 2.65,
             [.15,.084,.096,.103,.075,.06,.066,.056][j], .31*np.sin(i+j))
for onset,pitch in [(0,74),(.75,81),(2.25,77),(3,76),(4.5,72),(6,79),(6.75,81),
                    (8.25,84),(9,83),(10.5,79),(12,77),(13.5,81),(14.25,86),
                    (15,84),(16.5,79),(18,81),(19.5,77),(21,76),(22.5,69)]:
    note(music, onset, pitch, 4, .125, .22*np.cos(onset), 'bell')
    note(music, onset+.012, pitch-12, 2.6, .114, -.16)
ambience(music, .024)
write(music, 'mere.wav')
ring = score(6)
for i, key in enumerate((38,50,57,62,69,74,81,86,89)):
    note(ring, .06*i, key, 5.32, .44-i*.033, .6*np.sin(i*2), 'bell')
t = np.arange(len(ring))/rate
ring += (.4*np.sin(tau*(48*t+6*(1-np.exp(-12*t))))*np.exp(-2.3*t)*(1-np.exp(-40*t)))[:,None]
write(ring, 'ring.wav')
