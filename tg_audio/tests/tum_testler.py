"""Runs the whole tg_audio test suite and prints one line per test.

Every test gets a fresh render: a stale wav from a previous run has twice
caused a wrong conclusion in this project, so the output files are deleted
before anything runs.

Scripts named kulak_* are NOT run here. They play on the real sound card and
only a person can judge them; a suite that played audio would also block for
its duration.
"""
import glob
import io
import os
import re
import subprocess
import sys

NVGT = r"C:\nvgt\nvgt.exe"


def kos(komut):
    r = subprocess.run(komut, capture_output=True, text=True, timeout=600)
    return (r.stdout or "") + (r.stderr or "")


def main():
    os.chdir(os.path.dirname(os.path.abspath(__file__)))
    for f in glob.glob("out/*.wav"):
        os.remove(f)
    """Regenerated when ANY expected file is missing, not just when the folder
    is empty. The old check only fired on a fresh checkout, so a newly added
    tone would never reach a machine that already had the previous set - and
    the test needing it would fail on a missing file instead of on a finding.
    The expected names are read from ton_uret.py so the two cannot drift."""
    beklenen = re.findall(r'yaz\("(audio/[^"]+)"', io.open(
        "ton_uret.py", encoding="utf-8").read())
    if not beklenen or any(not os.path.exists(f) for f in beklenen):
        kos([sys.executable, "ton_uret.py"])

    betikler = sorted(glob.glob("[0-9]*.nvgt"))
    gecen = basarisiz = 0
    for b in betikler:
        ad = os.path.splitext(b)[0]
        cikti = kos([NVGT, "-q", b])
        sonuc = [l for l in cikti.splitlines() if l.startswith("SONUC")]
        """UYARI counts as a failure. A warning that only prints is a check
        that cannot fail: 07's pass-through warning printed while the on and
        ustte cases rendered balanced and passed anyway."""
        kotu = [l for l in cikti.splitlines()
                if "system exception" in l or "ERROR" in l or "UYARI" in l]
        """These render instead of asserting in-script; the assertion lives
        in python because only python can read the wav back."""
        ek = {"04b_stop_fade": ["basamak_kontrol.py", "out/04b_kesme.wav"],
              "04b_dsp": ["basamak_kontrol.py", "out/04b_dsp.wav"],
              "04c_shutdown_fade": ["basamak_kontrol.py", "out/04c_kapanis.wav"],
              "07_hrtf_direction": ["yon_kontrol.py"],
              "07b_motion": ["hareket_kontrol.py"],
              "07c_listener_motion": ["dinleyici_kontrol.py"],
              "08_distance": ["mesafe_kontrol.py"],
              "08b_out_of_range": ["menzil_kontrol.py"],
              "08c_stress": ["yuk_kontrol.py"],
              "09_lifetime": ["yasam_kontrol.py"],
              "11_toplu_kapatma": ["toplu_kontrol.py"],
              "12_akis_surekliligi": ["akis_kontrol.py"],
              "13_yakalama": ["yakalama_kontrol.py"],
              "14_duraklatma": ["duraklatma_kontrol.py"],
              "15_oyun_api": [],
              "16_paket": [],
              "17_pan": ["pan_kontrol.py"],
              "22_kazanc_modu": ["kazanc_kontrol.py"],
              "23_pitch": ["pitch_kontrol.py"],
              "24_adim_parametreleri": ["adim_kontrol.py"],
              "25_okluzyon_sorgu": [],
              "26_okluzyon_filtresi": ["biquad_kontrol.py"],
              "27_okluzyon_uctan_uca": ["okluzyon_kontrol.py"],
              "30_dinleyici_ortami": ["ortam_kontrol.py"],
              "33_bus": ["bus_kontrol.py"],
              "28_harita_okluzyon": [],
              "18_legacy_mesafe": [],
              "19_yakin_alan": []}
        """04b renders two files: one without a spatialiser and one with.
        Both are checked, because the two go through different code - the DSP
        sits after the fader, so the fade is convolved with the HRIR."""
        if ad == "04b_stop_fade":
            cikti3 = kos([sys.executable] + ek["04b_dsp"])
            sonuc += [l for l in cikti3.splitlines() if l.startswith("SONUC")]
            kotu += [l for l in cikti3.splitlines() if l.startswith("  BASAMAK")]
        if ad in ek:
            cikti2 = kos([sys.executable] + ek[ad])
            """Both results are COMBINED, not replaced. Replacing hid the
            script's own checks entirely: a check added to 07 never showed up
            in the total because the python checker's line overwrote it."""
            sonuc += [l for l in cikti2.splitlines() if l.startswith("SONUC")]
            kotu += [l for l in cikti2.splitlines()
                     if l.startswith("  BASAMAK") or l.startswith("FAIL")]
        gp = gf = 0
        for l in sonuc:
            for parca in l.split():
                if parca.startswith("pass="):
                    gp += int(parca[5:])
                elif parca.startswith("fail="):
                    gf += int(parca[5:])
        satir = "SONUC pass=%d fail=%d" % (gp, gf) if sonuc else "SONUC YOK"
        if sonuc and gf == 0 and not kotu:
            gecen += 1
            print("OK    %-22s %s" % (ad, satir))
        else:
            basarisiz += 1
            print("FAIL  %-22s %s" % (ad, satir))
            for l in kotu[:4]:
                print("        " + l.strip())
    print("")
    print("TAKIM gecen=%d basarisiz=%d" % (gecen, basarisiz))
    return 1 if basarisiz else 0


if __name__ == "__main__":
    sys.exit(main())
