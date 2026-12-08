"""One-time bootstrap: writes placeholder sound effects and music loops (docs/AUDIO.md).

Everything is synthesized (no samples, nothing downloaded), so the audio system has something to
play until real sounds replace these files. Running it again overwrites the WAVs it writes; it
never touches the event and zone JSON files.

  python scripts/make_placeholder_audio.py [--only sfx|music] [--music-format ogg|wav]

Output: assets/audio/sfx/*.wav (22.05 kHz mono) and assets/audio/music/*.ogg (22.05 kHz mono Ogg
Vorbis; seamless loops: each track is a whole number of bars, and the tails of notes still
sounding at the end are wrapped around to the start).

Ogg needs the `soundfile` package (libsndfile). Keep it out of the system Python: a venv under
cache/ works, and is what the music was made with:

  python -m venv ../cache/tools/audio-venv
  ../cache/tools/audio-venv/Scripts/python -m pip install soundfile
  ../cache/tools/audio-venv/Scripts/python scripts/make_placeholder_audio.py --only music
"""

import argparse
import math
import os
import random
import struct
import wave

HERE = os.path.dirname(os.path.abspath(__file__))
WORKSPACE = os.path.dirname(os.path.dirname(HERE))
AUDIO = os.path.join(WORKSPACE, "assets", "audio")
RATE = 22050
TAU = 2.0 * math.pi
MUSIC_FORMAT = "ogg"


def write_wav(rel, samples, peak=0.85):
    """Normalizes to `peak` and writes 16-bit mono."""
    top = max(1e-9, max(abs(s) for s in samples))
    gain = peak / top
    path = os.path.join(AUDIO, rel)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with wave.open(path, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(RATE)
        w.writeframes(b"".join(struct.pack("<h", int(max(-1.0, min(1.0, s * gain)) * 32767)) for s in samples))
    print(f"  {rel}: {len(samples) / RATE:.2f} s")


def write_ogg(rel, samples, peak=0.85, quality=0.4):
    """Normalizes to `peak` and writes mono Ogg Vorbis (quality 0..1)."""
    import soundfile  # only needed for Ogg (see the module docstring)

    top = max(1e-9, max(abs(s) for s in samples))
    gain = peak / top
    path = os.path.join(AUDIO, rel)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    # libsndfile's compression level: 0 = best quality, 1 = smallest.
    with soundfile.SoundFile(path, "w", samplerate=RATE, channels=1, format="OGG", subtype="VORBIS", compression_level=1.0 - quality) as f:
        data = [max(-1.0, min(1.0, s * gain)) for s in samples]
        # Small blocks: one large write overflows the stack in libsndfile's Vorbis encoder.
        for i in range(0, len(data), 4096):
            f.write(data[i:i + 4096])
    print(f"  {rel}: {len(samples) / RATE:.2f} s, {os.path.getsize(path) // 1024} KB")


def write_music(name, samples, peak):
    if MUSIC_FORMAT == "ogg":
        write_ogg(f"music/{name}.ogg", samples, peak)
    else:
        write_wav(f"music/{name}.wav", samples, peak)


def silence(seconds):
    return [0.0] * int(seconds * RATE)


def mix_into(dst, src, at, gain=1.0, wrap=False):
    n = len(dst)
    for i, s in enumerate(src):
        j = at + i
        if j >= n:
            if not wrap:
                break
            j %= n
        dst[j] += s * gain


def midi(note):
    return 440.0 * 2.0 ** ((note - 69) / 12.0)


def env_ad(i, attack, decay_rate):
    t = i / RATE
    a = min(1.0, t / attack) if attack > 0 else 1.0
    return a * math.exp(-t * decay_rate)


def tone(freq, seconds, attack=0.005, decay=6.0, partials=((1, 1.0),), vibrato=0.0):
    out = []
    for i in range(int(seconds * RATE)):
        t = i / RATE
        f = freq * (1.0 + vibrato * math.sin(TAU * 5.0 * t))
        s = sum(a * math.sin(TAU * f * k * t) for k, a in partials)
        out.append(s * env_ad(i, attack, decay))
    return out


def sweep(f0, f1, seconds, decay=4.0, partials=((1, 1.0),)):
    out, phase = [], 0.0
    n = int(seconds * RATE)
    for i in range(n):
        f = f0 + (f1 - f0) * i / n
        phase += TAU * f / RATE
        out.append(sum(a * math.sin(phase * k) for k, a in partials) * env_ad(i, 0.004, decay))
    return out


def noise(seconds, decay=20.0, lowpass=0.5, attack=0.002, seed=1):
    rng = random.Random(seed)
    out, y = [], 0.0
    for i in range(int(seconds * RATE)):
        y += (rng.uniform(-1, 1) - y) * lowpass  # one-pole low pass: smaller = darker
        out.append(y * env_ad(i, attack, decay))
    return out


def add(*parts):
    n = max(len(p) for p in parts)
    out = [0.0] * n
    for p in parts:
        for i, s in enumerate(p):
            out[i] += s
    return out


def pluck(freq, seconds, decay=3.0, brightness=0.6):
    return tone(freq, seconds, 0.003, decay, ((1, 1.0), (2, 0.5 * brightness), (3, 0.25 * brightness), (4, 0.12 * brightness)))


def pad(freq, seconds, attack=1.2, release=1.2, level=1.0):
    n = int(seconds * RATE)
    out = []
    for i in range(n):
        t = i / RATE
        e = min(1.0, t / attack) * min(1.0, (seconds - t) / release) if seconds > 0 else 0.0
        s = math.sin(TAU * freq * t) + 0.35 * math.sin(TAU * freq * 2.003 * t) + 0.2 * math.sin(TAU * freq * 0.998 * t)
        out.append(s * max(0.0, e) * level)
    return out


def bell(freq, seconds, decay=1.6):
    return tone(freq, seconds, 0.002, decay, ((1, 1.0), (2.76, 0.45), (5.4, 0.25), (8.93, 0.12)))


# ---- sound effects ------------------------------------------------------------------------------


def make_sfx():
    print("sfx:")
    write_wav("sfx/ui_click.wav", add(tone(1800, 0.05, 0.001, 90), noise(0.03, 120, 0.9, seed=2)), 0.6)
    write_wav("sfx/ui_error.wav", add(tone(220, 0.12, 0.003, 18, ((1, 1), (3, 0.3))), [0.0] * int(0.1 * RATE) + tone(180, 0.18, 0.003, 14, ((1, 1), (3, 0.3)))), 0.6)
    write_wav("sfx/ui_notify.wav", add(bell(midi(84), 0.6, 6), [0.0] * int(0.09 * RATE) + bell(midi(88), 0.7, 5)), 0.6)
    for k in range(4):
        step = add(noise(0.12, 38 + k * 4, 0.18 + 0.04 * k, seed=10 + k), tone(70 + 9 * k, 0.08, 0.002, 45))
        write_wav(f"sfx/footstep_{k + 1}.wav", step, 0.7)
    write_wav("sfx/swing.wav", [s * math.sin(math.pi * i / (0.28 * RATE)) for i, s in enumerate(noise(0.28, 2.0, 0.35, 0.03, seed=20))], 0.7)
    for k in range(2):
        write_wav(f"sfx/hit_{k + 1}.wav", add(noise(0.18, 25, 0.5, seed=30 + k), tone(140 - 20 * k, 0.15, 0.002, 30, ((1, 1), (2.3, 0.4)))), 0.8)
    write_wav("sfx/crit.wav", add(noise(0.25, 16, 0.7, seed=40), tone(110, 0.25, 0.002, 18, ((1, 1), (2.3, 0.5))), bell(midi(91), 0.3, 12)), 0.9)
    write_wav("sfx/hurt.wav", add(noise(0.22, 18, 0.25, seed=41), sweep(260, 120, 0.22, 10, ((1, 1), (2, 0.3)))), 0.8)
    write_wav("sfx/block.wav", add(bell(midi(76), 0.35, 14), noise(0.08, 60, 0.9, seed=42)), 0.8)
    write_wav("sfx/miss.wav", [s * math.sin(math.pi * i / (0.2 * RATE)) for i, s in enumerate(noise(0.2, 3.0, 0.6, 0.02, seed=43))], 0.5)
    write_wav("sfx/heal.wav", add(*[[0.0] * int(i * 0.07 * RATE) + bell(midi(n), 0.8, 4.5) for i, n in enumerate((72, 76, 79, 84))]), 0.6)
    write_wav("sfx/cast_release.wav", add(sweep(300, 1200, 0.35, 6, ((1, 1), (2, 0.25))), noise(0.35, 8, 0.8, 0.05, seed=44)), 0.7)
    write_wav("sfx/body_fall.wav", add(noise(0.4, 12, 0.12, seed=50), tone(55, 0.3, 0.003, 14)), 0.8)
    write_wav("sfx/ground_slam.wav", add(noise(1.0, 4.5, 0.1, seed=51), tone(40, 0.8, 0.004, 5), noise(0.15, 30, 0.8, seed=52)), 0.95)
    write_wav("sfx/gather_done.wav", add(pluck(midi(79), 0.4, 9), [0.0] * int(0.08 * RATE) + pluck(midi(84), 0.5, 7)), 0.6)
    write_wav("sfx/levelup.wav", add(*[[0.0] * int(i * 0.12 * RATE) + pluck(midi(n), 1.2, 3.0) for i, n in enumerate((67, 72, 76, 79, 84))]), 0.7)
    write_wav("sfx/realm_enter.wav", add(sweep(120, 600, 1.2, 2.2, ((1, 1), (1.5, 0.4), (2, 0.2))), noise(1.2, 2.5, 0.3, 0.3, seed=60)), 0.7)


# ---- music --------------------------------------------------------------------------------------


def make_music():
    print("music (this takes a little while):")
    # Town: 112 BPM, 16 bars of 4/4, I-V-vi-IV in C with a plucked arpeggio, bass and a soft pad.
    bpm, bars = 112, 16
    beat = 60.0 / bpm
    town = silence(bars * 4 * beat)
    chords = [(48, (60, 64, 67)), (43, (59, 62, 67)), (45, (57, 60, 64)), (41, (57, 60, 65))]
    arp = (0, 1, 2, 1, 2, 1, 0, 2)
    melody = [72, None, 76, 74, 72, None, 67, None, 71, None, 74, 72, 71, None, 67, None,
              69, None, 72, 71, 69, None, 64, None, 65, None, 69, 67, 65, 64, 62, None]
    for bar in range(bars):
        root, notes = chords[bar % 4]
        t0 = int(bar * 4 * beat * RATE)
        mix_into(town, pluck(midi(root - 12), 4 * beat + 0.5, 1.3, 0.3), t0, 0.55, wrap=True)
        mix_into(town, pluck(midi(root), 2 * beat + 0.5, 2.0, 0.3), t0 + int(2 * beat * RATE), 0.3, wrap=True)
        for i, a in enumerate(arp):
            mix_into(town, pluck(midi(notes[a]), beat, 5.0), t0 + int(i * beat / 2 * RATE), 0.22, wrap=True)
        mix_into(town, pad(midi(notes[1]), 4 * beat, 0.6, 0.6, 0.6), t0, 0.06, wrap=True)
        if bar >= 4:  # the tune comes in after the first four bars
            for i in range(8):
                n = melody[(bar % 4) * 8 + i]
                if n is not None:
                    mix_into(town, tone(midi(n), beat * 1.2, 0.01, 3.0, ((1, 1), (2, 0.3), (3, 0.1)), 0.004), t0 + int(i * beat / 2 * RATE), 0.2, wrap=True)
    write_music("town", town, 0.8)

    # Crypt: 60 BPM, 8 bars, an A minor drone with a slow swell, low pulses and distant bells.
    beat = 1.0
    bars = 8
    crypt = silence(bars * 4 * beat)
    n = len(crypt)
    for i in range(n):
        t = i / RATE
        swell = 0.6 + 0.4 * math.sin(TAU * t / (bars * 4 * beat))  # one swell per loop: seamless
        crypt[i] += swell * (0.5 * math.sin(TAU * midi(33) * t) + 0.25 * math.sin(TAU * midi(40) * t + 0.3 * math.sin(TAU * 0.25 * t)))
    for bar in range(bars):
        t0 = int(bar * 4 * beat * RATE)
        mix_into(crypt, tone(midi(33), 1.5, 0.01, 2.5, ((1, 1), (2, 0.5))), t0, 0.5, wrap=True)
        mix_into(crypt, tone(midi(33), 1.5, 0.01, 2.5, ((1, 1), (2, 0.5))), t0 + int(2.5 * beat * RATE), 0.35, wrap=True)
    for when, note in ((1.0, 81), (6.5, 76), (11.0, 79), (17.0, 77), (21.5, 72), (27.0, 76)):
        mix_into(crypt, bell(midi(note), 4.0, 0.9), int(when * RATE), 0.18, wrap=True)
    write_music("crypt", crypt, 0.75)

    # Shrine: slow pad chords, Fmaj7 / Cmaj7 / Dm9 / Bbmaj7, eight seconds each.
    shrine = silence(32.0)
    for k, notes in enumerate(((53, 57, 60, 64), (48, 55, 59, 64), (50, 57, 60, 64), (46, 53, 57, 62))):
        for nn in notes:
            mix_into(shrine, pad(midi(nn), 9.5, 2.5, 3.0), int(k * 8.0 * RATE), 0.2, wrap=True)
        mix_into(shrine, bell(midi(notes[-1] + 12), 3.0, 1.2), int((k * 8.0 + 2.0) * RATE), 0.08, wrap=True)
    write_music("shrine", shrine, 0.7)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--only", choices=("sfx", "music"))
    ap.add_argument("--music-format", choices=("ogg", "wav"), default="ogg")
    args = ap.parse_args()
    global MUSIC_FORMAT
    MUSIC_FORMAT = args.music_format
    if args.only != "music":
        make_sfx()
    if args.only != "sfx":
        make_music()


if __name__ == "__main__":
    main()
