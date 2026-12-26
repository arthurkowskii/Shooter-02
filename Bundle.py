import hashlib
import os
import re
import shutil
import subprocess
import sys
import xml.etree.ElementTree as ET
import zipfile
from collections import Counter
from pathlib import Path

root = Path(os.environ.get("SKII_BANKS", r"Z:\SKII BANKS"))
stage = Path("build/Factory")
samples = stage / "Samples"
package = Path("dist/Shooter-02-Factory.zip")


def verify():
    with zipfile.ZipFile(package) as archive:
        bad = archive.testzip()
        if bad:
            raise ValueError(bad)
        entries = {Path(s) for s in archive.namelist()}
        patches = [p for p in entries if p.suffix == ".krz"]
        if not patches or len(entries) != len(archive.namelist()):
            raise ValueError("Missing presets or duplicate paths")
        for p in patches:
            patch = ET.fromstring(archive.read(p.as_posix()))
            for key in ["ir"] + [f"B{i}_" for i in range(16)]:
                for s in patch.get(key, "").split("|"):
                    if s and (Path(s).is_absolute() or Path("Samples") / s not in entries):
                        raise ValueError((p, key, s))
        print(len(entries), "entries verified,", len(patches), "portable presets")


if "--verify" in sys.argv:
    verify()
    sys.exit()

rules = [
    ("03_PROJECTILES/Ricochets", "ricochet"),
    ("03_PROJECTILES/Shells", "casing|bullet.shell|shell.drop"),
    ("03_PROJECTILES/Bullet Passbys", "bullet.*(by|whiz|pass)|whizz|guns.fly by|projectile.*by"),
    ("04_LOW_END/Kicks", r"(?<![a-z])kick(?![a-z])|bass.drum"),
    ("06_SCIFI/Retro Arcade", "8.?bit|16.?bit|arcade|retro|chiptune"),
    ("05_ENERGY/EMF", "emf|electro.?magnetic|magnetic.field"),
    ("05_ENERGY/Electricity", "electric|spark|tesla|voltage|short.circuit"),
    ("05_ENERGY/Discharges", "discharge|zap|plasma"),
    ("05_ENERGY/Charges", "charge.up|charging|power.up"),
    ("06_SCIFI/Lasers", "laser|blaster|lazer"),
    ("02_MECHANICAL/Reloads", "reload|magazine|cocking|gun.*mechanism"),
    ("02_MECHANICAL/Servos", "servo|hydraulic|pneumatic"),
    ("02_MECHANICAL/Hardware", "spring|ratchet|trigger|gun.foley|metal.*bolt"),
    ("11_TAILS/Reflections", r"\btails?\b|gun.*echo|reverb.*tail"),
    ("08_EXPLOSIONS/Blasts", "explosion|expldsgn|grenade|detonat"),
    ("04_LOW_END/Thumps", "thump|sub.?bass|bass.drop|boom|low.end"),
    ("09_WHOOSHES/Movement", "whoosh|swoosh|swish|fly.?by|pass.?by"),
    ("06_SCIFI/Futuristic", "sci.?fi|robot|futuristic"),
    ("01_FIREARMS/Shotguns", "shotgun|12.?gauge"),
    ("01_FIREARMS/Pistols", "pistol|revolver|glock|beretta|handgun"),
    ("01_FIREARMS/Rifles", "rifle|ak.?47|sniper|machine.?gun|smg"),
    ("01_FIREARMS/Shots", "gunshot|gun.fire|gun.shot|firearm"),
    ("07_IMPACTS/Metal", "metal.*(hit|impact|slam)|(hit|impact).*metal"),
    ("07_IMPACTS/Hits", "impact|smash|punch|slam|cinematic.hit"),
    ("10_TEXTURES/Digital", "glitch|distort|static.noise"),
    ("10_TEXTURES/Air", "airbrst|airhiss|steam|air.burst"),
]


def classify(p):
    s = p.as_posix().lower()
    if "/impulse responses/" in s:
        return "13_IMPULSE_RESPONSES/" + p.parent.name
    if "krotos gun foley" in s:
        return "02_MECHANICAL/Gun Foley"
    if "krotos sci-fi weapons" in s:
        return "06_SCIFI/Weapons"
    for folder, pattern in rules:
        if re.search(pattern, p.stem.lower().replace("_", " ")):
            return folder
    for token, folder in [
        ("krotos weapons", "01_FIREARMS/Other"),
        ("krotos mechanical", "02_MECHANICAL/Machines"),
        ("krotos magic", "05_ENERGY/Magic"),
        ("krotos whooshes", "09_WHOOSHES/Movement"),
        ("guns/fly by", "03_PROJECTILES/Bullet Passbys"),
        ("foley_skii/", "12_ORGANIC/SKII"),
        ("/soundly/", "10_TEXTURES/Soundly Foley"),
    ]:
        if token in s:
            return folder


subprocess.run([sys.executable, "Presets.py", "--bundle"], check=True)
presets = {p.name: ET.parse(p) for p in Path("build/Presets").glob("*.krz")}
keys = [f"B{i}_" for i in range(16)]
required = {Path(s) for t in presets.values() for k in keys for s in t.getroot().get(k, "").split("|") if s}
seen, paths, counts = {}, {}, Counter()
used = set()
for base in ("FOLEY-OUT", "FOLEY_SKII"):
    for src in sorted((root / base).rglob("*.wav")):
        if src.name.startswith("._"):
            continue
        rel = src.relative_to(root)
        folder = classify(rel)
        if not folder and rel not in required:
            continue
        if src.stat().st_size > 64000000 and rel not in required:
            continue
        with src.open("rb") as f:
            header = f.read(12)
            if header[:4] != b"RIFF" or header[8:] != b"WAVE":
                continue
            f.seek(0)
            digest = hashlib.file_digest(f, "sha256").hexdigest()
        if digest not in seen:
            dest = Path(folder or "10_TEXTURES/Factory") / src.name
            if dest in used:
                dest = dest.with_stem(dest.stem + "-" + digest[:8])
            used.add(dest)
            target = samples / dest
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(src, target)
            seen[digest] = dest
            counts[dest.parts[0]] += 1
        paths[rel] = seen[digest]
    print(base, counts, flush=True)

(stage / "Presets").mkdir(exist_ok=True)
for name, tree in presets.items():
    patch = tree.getroot()
    for key in keys:
        if patch.get(key):
            patch.set(key, "|".join(str(paths[Path(s)]) for s in patch.get(key).split("|")))
    tree.write(stage / "Presets" / name, encoding="utf-8")

Path("dist").mkdir(exist_ok=True)
with zipfile.ZipFile(package, "w") as archive:
    for dest in seen.values():
        archive.write(samples / dest, Path("Samples") / dest)
    for name in presets:
        archive.write(stage / "Presets" / name, Path("Presets") / name)
print(len(seen), "unique WAVs,", len(presets), "presets")
