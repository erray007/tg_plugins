"""Generates the synthetic test files. Synthetic on purpose: a real game sound
has its own envelope and spectrum, and a measurement taken on one cannot
distinguish the engine's behaviour from the file's content."""
import math
import struct


def yaz(yol, hiz, kanal, saniye, frekans, genlik=0.5, fade_ms=0.0):
    """fade_ms matters more than it looks. A sine starting at phase zero has
    no step in its SAMPLE VALUES - it rises from 0.0 exactly as the waveform
    does - so a step detector reports it clean. But its ENERGY starts
    instantly: silence to full amplitude in one sample is a broadband
    transient, and it is audible as a click at every start.

    That cost half a morning. The user heard a pop on every onset, the
    offline render showed a flawless onset, and two eliminations (the
    spatialiser, then the load/close path) were spent before a controlled
    test - same engine, same path, only the attack differing - showed the
    tone itself was the source. Real game sounds never did it; they have an
    attack.

    So listening material gets a fade and measurement material does not,
    and the choice is explicit rather than accidental."""
    n = int(hiz * saniye)
    fn = int(hiz * fade_ms / 1000.0)
    veri = bytearray()
    for i in range(n):
        v = genlik * math.sin(2.0 * math.pi * frekans * i / hiz)
        if fn > 0 and i < fn:
            v *= i / float(fn)
        s = int(max(-1.0, min(1.0, v)) * 32767)
        for _ in range(kanal):
            veri += struct.pack("<h", s)
    blok = kanal * 2
    govde = bytes(veri)
    with open(yol, "wb") as f:
        f.write(b"RIFF")
        f.write(struct.pack("<I", 36 + len(govde)))
        f.write(b"WAVEfmt ")
        f.write(struct.pack("<IHHIIHH", 16, 1, kanal, hiz, hiz * blok, blok, 16))
        f.write(b"data")
        f.write(struct.pack("<I", len(govde)))
        f.write(govde)
    print("yazildi", yol, hiz, "Hz", kanal, "kanal", saniye, "s", frekans, "Hz")


if __name__ == "__main__":
    yaz("audio/tone440_st_48k.wav", 48000, 2, 1.0, 440.0)
    yaz("audio/tone440_mono_48k.wav", 48000, 1, 1.0, 440.0)
    yaz("audio/tone440_st_44k.wav", 44100, 2, 1.0, 440.0)
    # Listening files: 5 ms fade, so an ear test cannot manufacture the
    # very artefact it is listening for.
    yaz("audio/tone440_st_48k_10s.wav", 48000, 2, 10.0, 440.0, 0.5, 5.0)
    yaz("audio/tone440_fade5.wav", 48000, 2, 10.0, 440.0, 0.5, 5.0)
    yaz("audio/tone440_ani_10s.wav", 48000, 2, 10.0, 440.0, 0.5, 0.0)
