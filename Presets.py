from pathlib import Path
import os
import sys
import xml.etree.ElementTree as ET

root = Path(os.environ.get("SKII_BANKS", r"Z:\SKII BANKS"))
packs = root / "FOLEY-OUT/PACKS"
real = packs / "KROTOS/Krotos Weapons SFX Library WAV/Real-world Weapons"
scifi = packs / "KROTOS/Krotos Sci-Fi Weapons SFX Library WAV/SciFi Weapons"
soundly = packs / "SOUNDLY"
output = Path(os.environ["APPDATA"]) / "SKII/Shooter 02/Presets"
bundle = "--bundle" in sys.argv
files = {}
if bundle:
    output = Path(__file__).resolve().parent / "build/Presets"


class Patch:
    def __init__(self, title, **values):
        self.xml = ET.Element("Shooter02", title=title)
        self.values = dict(Master=-7, L2_Synth=0)
        self.values.update(values)

    def bank(self, index, folder, pattern, level, **params):
        paths = sorted(folder.glob(pattern))
        if not 1 <= len(paths) <= 5:
            raise ValueError((folder, pattern, len(paths)))
        key = f"B{index}_"
        if bundle:
            for path in paths:
                files[path] = Path("Samples") / path.parent.relative_to(root)
            paths = [path.relative_to(root) for path in paths]
        self.xml.set(key, "|".join(map(str, paths)))
        self.values[key+"Level"] = level
        self.values.update({key+k: v for k, v in params.items()})

    def save(self):
        for key, value in self.values.items():
            ET.SubElement(self.xml, "PARAM", id=key, value=str(value))
        output.mkdir(parents=True, exist_ok=True)
        path = output / (self.xml.get("title") + ".krz")
        ET.indent(self.xml)
        ET.ElementTree(self.xml).write(path, encoding="utf-8")
        if bundle:
            files[path] = Path("Presets")
        print(path.name)


def mechanism(p):
    p.bank(0, soundly, "*SND130618.wav", -10, End=8, Speed=1.12, PitchVar=0.65, Release=16)


def room(p):
    p.bank(12, real, "Beretta Single Shot Mid in a Stairwell-*.wav", -10,
           Start=1.3, Attack=12, Speed=0.84, GainVar=1.2)


def factory():
    for label, base, rate, freq in [
        ("AK47", "AK47 Single Shot Natural", 600, 66),
        ("M4", "M4 Natural Single Shot", 820, 79),
        ("Winchester", "Winchester Single Shot Natural", 180, 51),
        ("Dragunov", "Dragunov Single Shot Natural", 260, 46),
        ("MP5", "Silenced MP5 Single Shot Natural", 800, 88),
    ]:
        p = Patch("Field - "+label, RPM=rate, L1_Delay=5, L2_Synth=0.24, L2_Hz=freq,
                  L2_Delay=9, L2_Length=145, L3_Delay=48, L3_Filter=5200)
        mechanism(p)
        p.bank(4, real, base+" Near*.wav", -1, PitchVar=0.35, GainVar=0.8)
        p.bank(12, real, base+" Far*.wav", -11, Attack=18, PitchVar=0.2)
        p.save()
    p = Patch("Field - Beretta Stairwell", L1_Delay=4, L2_Synth=0.18, L2_Hz=90, L3_Delay=38)
    p.bank(0, real, "Beretta Natural Single Shot Mechanical Near*.wav", -10, End=3, Release=40)
    p.bank(4, real, "Beretta Natural Single Shot Punchy Near*.wav", -1, PitchVar=0.3)
    room(p)
    p.save()
    p = Patch("Field - Pump Action", L1_Delay=6, L2_Synth=0.4, L2_Hz=50, L2_Length=280, L3_Delay=65)
    p.bank(0, soundly, "*SND6035.wav", -8, End=7, Speed=1.24, Release=32)
    p.bank(4, soundly, "*SND117315*.wav", 0, PitchVar=0.4, Trim=1)
    p.bank(5, real, "Pump Action Shotgun Processed Near*.wav", -9, Speed=0.91)
    room(p)
    p.save()
    p = Patch("SciFi - Arc Handgun", L0_Synth=0.18, L0_FM=3, L0_Hz=820, L0_Sweep=17,
              L0_Length=95, L2_Synth=0.32, L2_Hz=72, L3_Delay=42)
    p.bank(4, scifi, "PowerfulSciFiHandgun_Dry*.wav", -1, Trim=1, PitchVar=0.6)
    room(p)
    p.save()
    p = Patch("SciFi - Charged Sniper", Charge=2110, L2_Synth=0.45, L2_Hz=47, L2_Length=310)
    p.bank(0, scifi, "ChargeupSniper*.wav", -4)
    p.bank(4, real, "Dragunov Single Shot Natural Near*.wav", -4, Speed=0.85)
    room(p)
    p.save()


def protocol():
    own = root / "FOLEY_SKII"

    def arc(p, slot=1):
        p.bank(slot, own, "ELECEmf_Electromagnetic Crackles*.wav", -3,
               Start=97.58, End=99.45, Attack=1, Release=55, PitchVar=1.6)

    def coil(p, level=-4):
        p.bank(5, own, "ELECEmf_Electric Field 04*.wav", level, Start=86.65, End=88.3,
               Attack=3, Release=245, PitchVar=0.8, Bend=8, BendMs=115)

    def overload(p):
        p.bank(0, own, "ELECEmf_Induction Cooktop Startup*.wav", -3,
               Start=16.48, End=18.45, Attack=33, Release=145, Bend=-13, BendMs=730)

    def sub(p):
        p.bank(8, own, "ELECEmf_Electric Field 05*.wav", -3, Start=0.35, End=1.05,
               Attack=6, Release=210, Speed=0.94)

    p = Patch("Protocol - Tesla Revolver", L1_Delay=11, L2_Delay=14, L2_Hz=68, L2_Synth=0.27,
              L3_Delay=47, L3_Filter=6400)
    mechanism(p)
    arc(p)
    p.bank(4, real, "Beretta Natural Single Shot Punchy Near*.wav", -3, Speed=0.89, PitchVar=0.4)
    coil(p)
    sub(p)
    room(p)
    p.save()
    p = Patch("Protocol - Voltaic Rifle", L1_Delay=7, L1_Hz=238, L1_Synth=0.17, L1_FM=3.1,
              L1_Ratio=2.65, L1_Sweep=13, L2_Hz=73, L2_Synth=0.32, L3_Delay=31, RPM=480)
    arc(p)
    p.bank(4, real, "M4 Natural Single Shot Near*.wav", -3, PitchVar=0.43)
    coil(p,-2)
    p.bank(12, real, "M4 Natural Single Shot Far*.wav", -14, Attack=32)
    p.save()
    p = Patch("Protocol - Arc Shotgun", L1_Delay=17, L2_Delay=25, L2_Synth=0.42, L2_Hz=46,
              L2_Length=350, L3_Delay=80, L1_Drive=2, Master=-9)
    arc(p)
    p.bank(4, soundly, "*SND117315*.wav", -2, Trim=1, PitchVar=0.45)
    coil(p)
    p.bank(6, scifi, "PowerfulSciFiHandgun_Dry*.wav", -10, Speed=0.72, Trim=1)
    sub(p)
    room(p)
    p.save()
    p = Patch("Protocol - Induction SMG", Burst=1, RPM=810, Jitter=1.5, L1_Delay=3,
              L2_Hz=97, L2_Length=75, L2_Synth=0.26, L3_Delay=16, Master=-9)
    arc(p)
    p.bank(4, real, "Silenced MP5 Single Shot Natural Near*.wav", -1, PitchVar=0.6, End=12, Release=65)
    p.bank(5, own, "ELECEmf_Electric Field 01*.wav", -2, Start=70.4, End=70.96, Attack=1,
           Release=62, Speed=1.42, PitchVar=1.3, Bend=12, BendMs=70)
    p.bank(12, own, "ELECEmf_Magnetic Field Soft 02*.wav", -11, Start=23.8, End=24.9, Attack=20, Release=220)
    p.save()
    p = Patch("Protocol - Coil Cannon", Charge=951, L2_Hz=39, L2_Length=490, L2_Synth=0.52,
              L2_Sweep=29, L3_Delay=72, Master=-9)
    overload(p)
    p.bank(4, real, "Heavy Shotgun Processed Near*.wav", -2, Speed=0.73, PitchVar=0.27)
    p.bank(5, soundly, "*SND13639.wav", -3, End=16, Release=290)
    sub(p)
    room(p)
    p.save()
    p = Patch("Protocol - Capacitor Overload", Charge=930, L0_Synth=0.12, L0_Hz=1200,
              L0_Sweep=-32, L0_Length=2450, L0_FM=4, L2_Synth=0.43, L2_Hz=50, L3_Delay=35)
    overload(p)
    arc(p,4)
    coil(p,-1)
    p.bank(6, soundly, "*SND133269.wav", -4, Start=81.8, Attack=4, Speed=0.7)
    room(p)
    p.save()
    p = Patch("Protocol - Battery Depletion", L1_Delay=45, L1_Hz=85, L1_Synth=0.18,
              L1_Sweep=33, L1_Length=1400, L1_FM=1.6, L3_Delay=510)
    mechanism(p)
    p.bank(4, own, "ELECEmf_Magnetic Field Soft 02*.wav", -1, Start=23.55, End=26.6,
           Attack=12, Release=450, Bend=19, BendMs=580, Speed=0.58)
    arc(p,12)
    p.save()
    p = Patch("Protocol - Capacitor Reload", L1_Delay=175, L2_Delay=420, L3_Delay=900)
    p.bank(0, soundly, "*SND6035.wav", -3, Trim=1, End=17, Release=38)
    p.bank(4, soundly, "*SND133256.wav", 0, Speed=1.17)
    p.bank(8, own, "ELECEmf_Magnetic Field Bassy 01*.wav", -1, Start=1.09, End=2.25, Attack=7, Release=220)
    arc(p,12)
    p.save()
    p = Patch("Protocol - Overheat Vent", L1_Delay=55, L3_Delay=240, L3_Filter=4400, Master=-5)
    mechanism(p)
    p.bank(4, own, "AIRHiss_Steam Wand 01*.wav", 3, Start=52, End=76, Attack=28, Release=790, Speed=0.81)
    p.bank(5, own, "AIRBrst_Tiny Pressurized Air 01*.wav", 1, Trim=1, End=27, Release=240)
    p.bank(12, own, "ELECEmf_Electric Field 03*.wav", -3, Start=19.7, End=29, Attack=50, Release=580)
    p.save()
    p = Patch("Protocol - Electrical Malfunction", Jitter=24, L1_Delay=85, L3_Delay=365)
    arc(p)
    p.bank(4, own, "ELECEmf_Morse Communication 01*.wav", -1, Start=94.4, End=99.8,
           Attack=5, Release=75, PitchVar=4, GainVar=1.5)
    p.bank(5, own, "ELECEmf_iPhone EM Comms 01*.wav", -2, Start=30.56, End=31.75,
           Attack=11, Release=120, PitchVar=3)
    p.bank(12, soundly, "*SND130618.wav", -7, Start=40, End=49, Attack=2, Speed=0.76)
    p.save()


if __name__ == "__main__":
    factory()
    protocol()
    if bundle:
        with (output.parent / "Factory.iss").open("w", encoding="utf-8-sig") as manifest:
            for source, folder in sorted(files.items()):
                flags = "onlyifdoesntexist uninsneveruninstall" if source.suffix == ".krz" else "ignoreversion"
                print(f'Source: "{source}"; DestDir: "{{userappdata}}\\SKII\\Shooter 02\\{folder}"; Flags: {flags}', file=manifest)
