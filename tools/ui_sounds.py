"""Requiem's interface sounds, synthesised from nothing (no recording, no sample of anyone's):
python -I tools/ui_sounds.py writes assets/sounds/<name>.wav, 44.1 kHz mono 16-bit, which the
build puts into Requiem.dll (Requiem.rc, ids 102 to 106).

    suspicious  47 becomes suspected (the meter turns yellow): two soft notes going up
    spotted     47 is spotted (red): a short, sharper stab
    trespass    47 walks into a place his clothes do not allow: two low muted knocks
    hostile     the same in a hostile area: lower, rougher, three knocks
    objective   an objective ticked off: a bright three-note chime

Each is short and quiet next to the game: they tell, they do not startle."""
from pathlib import Path
import wave

import numpy as np

RATE = 44100
OUT = Path(__file__).resolve().parent.parent / "assets" / "sounds"


def t(seconds):
    return np.arange(int(RATE * seconds)) / RATE


def envelope(n, attack, decay):
    """Rises in "attack" seconds, then dies away exponentially ("decay": time to 1/e)."""
    x = np.arange(n) / RATE
    rise = np.clip(x / max(attack, 1e-4), 0, 1)
    return rise * np.exp(-np.maximum(x - attack, 0) / decay)


def tone(freq, seconds, attack=0.004, decay=0.15, partials=((1, 1.0),), detune=0.0):
    x = t(seconds)
    s = np.zeros_like(x)
    for ratio, gain in partials:
        f = freq * ratio
        s += gain * np.sin(2 * np.pi * f * x)
        if detune:  # a second voice slightly off: a softer, wider note
            s += gain * 0.6 * np.sin(2 * np.pi * f * (1 + detune) * x + 0.7)
    return s * envelope(len(x), attack, decay)


def lowpass(s, cutoff):
    """One-pole low-pass, run twice: takes the edge off a square or a noise."""
    a = np.exp(-2 * np.pi * cutoff / RATE)
    for _ in range(2):
        y = np.empty_like(s)
        acc = 0.0
        for i, v in enumerate(s):
            acc = (1 - a) * v + a * acc
            y[i] = acc
        s = y
    return s


def place(total, parts):
    """Mixes (start in seconds, signal) into one track of "total" seconds."""
    out = np.zeros(int(RATE * total))
    for start, s in parts:
        i = int(RATE * start)
        n = min(len(s), len(out) - i)
        out[i:i + n] += s[:n]
    return out


def room(s, tail=0.25, mix=0.18):
    """A small room: a few decaying echoes, enough to keep the sounds from being dry beeps."""
    out = s.copy()
    for delay, gain in ((0.023, 0.5), (0.041, 0.4), (0.067, 0.3), (0.097, 0.22), (0.131, 0.15)):
        d = int(RATE * delay)
        echo = np.zeros_like(s)
        echo[d:] = s[:-d]
        out += mix * gain * echo
    fade = np.ones_like(out)
    n = int(RATE * tail)
    fade[-n:] = np.linspace(1, 0, n) ** 2
    return out * fade


def write(name, s, peak):
    s = s / max(np.max(np.abs(s)), 1e-9) * peak
    data = (np.clip(s, -1, 1) * 32767).astype("<i2").tobytes()
    OUT.mkdir(parents=True, exist_ok=True)
    with wave.open(str(OUT / f"{name}.wav"), "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(RATE)
        w.writeframes(data)
    print(f"{name}.wav  {len(s) / RATE:.2f} s")


BELL = ((1, 1.0), (2.0, 0.28), (3.01, 0.12), (4.2, 0.05))
SOFT = ((1, 1.0), (2.0, 0.18), (3.0, 0.06))


def suspicious():
    # A4 then E5, the second held a little: a question rather than an alarm.
    return room(place(0.75, [(0.0, tone(440.0, 0.3, 0.012, 0.09, SOFT, 0.003)),
                             (0.11, tone(659.26, 0.6, 0.012, 0.2, SOFT, 0.003))]), 0.3)


def spotted():
    # Two close notes struck together (a minor second up high) over a low thump, cut short.
    hit = tone(830.6, 0.45, 0.002, 0.12, SOFT) + 0.8 * tone(880.0, 0.45, 0.002, 0.12, SOFT)
    thump = tone(110.0, 0.3, 0.002, 0.07, ((1, 1.0), (2, 0.3)))
    return room(place(0.6, [(0.0, 0.7 * thump), (0.0, hit), (0.09, 0.6 * hit)]), 0.25)


def knock(freq, seconds, rough):
    x = t(seconds)
    square = np.sign(np.sin(2 * np.pi * freq * x))
    noise = np.random.default_rng(47).standard_normal(len(x)) * rough
    return lowpass(square + noise, 900.0) * envelope(len(x), 0.002, 0.045)


def trespass():
    k = knock(196.0, 0.18, 0.15)
    return room(place(0.45, [(0.0, k), (0.13, 0.85 * knock(174.6, 0.18, 0.15))]), 0.2)


def hostile():
    k = knock(130.8, 0.2, 0.45)
    return room(place(0.7, [(0.0, k), (0.12, 0.9 * k), (0.24, 0.95 * knock(116.5, 0.25, 0.45))]), 0.25)


def objective():
    # C6, E6, G6 one after another, on a bell, the last one left to ring.
    notes = [(0.0, 1046.5, 0.25), (0.08, 1318.5, 0.3), (0.16, 1568.0, 0.6)]
    parts = [(start, tone(f, 1.1, 0.003, decay, BELL, 0.002)) for start, f, decay in notes]
    parts.append((0.0, 0.35 * tone(523.25, 1.0, 0.01, 0.4, SOFT)))
    return room(place(1.2, parts), 0.45, 0.25)


if __name__ == "__main__":
    write("suspicious", suspicious(), 0.55)
    write("spotted", spotted(), 0.6)
    write("trespass", trespass(), 0.55)
    write("hostile", hostile(), 0.6)
    write("objective", objective(), 0.55)
