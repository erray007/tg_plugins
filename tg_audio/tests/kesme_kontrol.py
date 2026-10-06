"""Asserts that 04b_stop_fade.nvgt's render contains no step.

A step is a sample-to-sample jump larger than the signal can produce on its
own. The render is a 440 Hz sine at 0.84 peak, so its largest legitimate
per-sample change is 0.84 * 2*pi*440/48000 = 0.0484. The threshold is twice
that: it can never flag the signal, and it cannot miss a cut to zero from
anywhere near the peak.

Printed per event rather than as a single verdict, because WHERE a step lands
is what identified which call caused it - the three at 298.7/746.7/1194.7 ms
were stop(), the one at 1642.7 ms was close() while playing.
"""
import math
import sys

from wav_kontrol import oku

YOL = "out/04b_kesme.wav"
GENLIK = 0.84
FREKANS = 440.0


def main():
    kanal, hiz, ornek = oku(YOL)
    if not kanal or not hiz:
        print("FAIL render okunamadi: " + YOL)
        return 1
    kol = ornek[0::kanal]
    mesru = GENLIK * 2.0 * math.pi * FREKANS / hiz
    esik = 2.0 * mesru
    olay = []
    en = 0.0
    for j in range(1, len(kol)):
        d = abs(kol[j] - kol[j - 1])
        if d > en:
            en = d
        if d > esik:
            olay.append((1000.0 * j / hiz, d))
    print("kare=%d mesru_maksimum=%.4f esik=%.4f en_buyuk_atlama=%.4f"
          % (len(kol), mesru, esik, en))
    for ms, d in olay[:10]:
        print("  BASAMAK %7.1f ms  atlama %.4f" % (ms, d))
    if olay:
        print("SONUC pass=0 fail=1  (%d basamak)" % len(olay))
        return 1
    print("SONUC pass=1 fail=0")
    return 0


if __name__ == "__main__":
    sys.exit(main())
