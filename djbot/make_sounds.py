"""make_sounds.py - the DJ Bot's own soundboard sounds, made from scratch (no downloads, nobody else's recordings).

    python djbot\\make_sounds.py [folder]      (default: ..\\sounds next to this script's folder)

Writes three short WAV files (48 kHz, 16-bit, stereo, peaks at -6 dB) for VirtualDJ's sampler pads:
    airhorn.wav  pad 1   three horn blasts  ("BWAAP BWAAP BWAAAAP")      !airhorn, !shoutout, the VIP greeting
    hype.wav     pad 2   a rising siren whoop, twice                       !hype, !djhype
    rewind.wav   pad 3   a record spun back and dropping                   !rewind
"""
import os
import sys
import wave

import numpy as np

RATE = 48000
PEAK = 0.5                     # -6 dB


def saw(freq, n, harmonics=40):
    """A band-limited sawtooth that follows freq (an array, Hz) - additive, so it never aliases."""
    phase = 2 * np.pi * np.cumsum(freq) / RATE
    out = np.zeros(n)
    for k in range(1, harmonics + 1):
        ok = freq * k < RATE * 0.45            # leave out what would fold back
        out += ok * np.sin(k * phase) / k
    return out


def envelope(n, attack=0.008, release=0.05):
    env = np.ones(n)
    a, r = int(attack * RATE), int(release * RATE)
    env[:a] = np.linspace(0, 1, a)
    env[-r:] = np.linspace(1, 0, r)
    return env


def blast(seconds, f0):
    n = int(seconds * RATE)
    t = np.arange(n) / RATE
    bend = np.where(t > seconds - 0.12, 1 - 0.18 * (t - (seconds - 0.12)) / 0.12, 1.0)   # the drop at the end
    wobble = 1 + 0.006 * np.sin(2 * np.pi * 6.5 * t)
    f = f0 * bend * wobble
    horn = saw(f, n) + 0.8 * saw(f * 1.26, n) + 0.5 * saw(f * 0.5, n)                    # a rough major-third horn
    horn = np.tanh(2.2 * horn)                                                            # brassy grit
    return horn * envelope(n)


def airhorn():
    gap = np.zeros(int(0.07 * RATE))
    return np.concatenate([blast(0.21, 415), gap, blast(0.21, 415), gap, blast(0.78, 415)])


def whoop(seconds, f_from, f_to):
    n = int(seconds * RATE)
    t = np.arange(n) / RATE
    f = f_from * (f_to / f_from) ** (t / seconds)
    f = f * (1 + 0.02 * np.sin(2 * np.pi * 9 * t))
    tone = np.sin(2 * np.pi * np.cumsum(f) / RATE)
    tone = 0.7 * tone + 0.3 * np.tanh(4 * tone) + 0.25 * saw(f, n, 12)
    return tone * envelope(n, 0.02, 0.12)


def hype():
    gap = np.zeros(int(0.05 * RATE))
    return np.concatenate([whoop(0.55, 380, 1250), gap, whoop(0.55, 380, 1250), gap, whoop(1.1, 300, 1600)])


def rewind():
    seconds = 1.5
    n = int(seconds * RATE)
    t = np.arange(n) / RATE
    # pulled back: the pitch races up and down a few times, then winds down to nothing
    f = 260 * (1 + 1.6 * np.abs(np.sin(2 * np.pi * 2.2 * t))) * np.exp(-1.1 * t) + 40
    tone = saw(f, n, 30) + 0.6 * saw(f * 1.5, n, 20)
    rng = np.random.default_rng(7)
    noise = np.convolve(rng.standard_normal(n), np.ones(24) / 24, mode="same")             # the scratchy part
    chop = 0.55 + 0.45 * np.sign(np.sin(2 * np.pi * (9 + 10 * t) * t))
    out = (np.tanh(1.8 * tone) + 0.35 * noise) * chop
    return out * envelope(n, 0.01, 0.25)


def write(path, mono):
    mono = mono / np.max(np.abs(mono)) * PEAK
    stereo = np.repeat((mono * 32767).astype(np.int16)[:, None], 2, axis=1)
    with wave.open(path, "wb") as w:
        w.setnchannels(2)
        w.setsampwidth(2)
        w.setframerate(RATE)
        w.writeframes(stereo.tobytes())
    print("wrote", path, f"({len(mono) / RATE:.2f} s)")


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    folder = sys.argv[1] if len(sys.argv) > 1 else os.path.join(here, "..", "sounds")
    os.makedirs(folder, exist_ok=True)
    write(os.path.join(folder, "airhorn.wav"), airhorn())
    write(os.path.join(folder, "hype.wav"), hype())
    write(os.path.join(folder, "rewind.wav"), rewind())


if __name__ == "__main__":
    main()
