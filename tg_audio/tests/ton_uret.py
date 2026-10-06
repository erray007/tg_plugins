"""Generates the synthetic test files. Synthetic on purpose: a real game sound
has its own envelope and spectrum, and a measurement taken on one cannot
distinguish the engine's behaviour from the file's content."""
import math
import struct


def yaz(yol, hiz, kanal, saniye, frekans, genlik=0.5):
    n = int(hiz * saniye)
    veri = bytearray()
    for i in range(n):
        v = genlik * math.sin(2.0 * math.pi * frekans * i / hiz)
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
