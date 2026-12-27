import argparse
import hashlib
import json
import os
import re
import struct
import xml.etree.ElementTree as ET
import zipfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import numpy as np
import soundfile as sf


root = Path(os.environ["APPDATA"]) / "SKII/Shooter 02/Samples"
build = Path(__file__).resolve().parent / "build"
cache = build / "measurements.json"


def descriptions(path):
    fields = set()
    with path.open("rb") as f:
        f.seek(12)
        while len(header := f.read(8)) == 8:
            kind, size = struct.unpack("<4sI", header)
            end = f.tell() + size + size % 2
            if kind == b"bext":
                fields.add(f.read(min(256, size)).split(b"\0")[0].decode("utf8", "ignore"))
            elif kind == b"LIST" and f.read(4) == b"INFO":
                while f.tell() + 8 <= end:
                    item = f.read(8)
                    if len(item) != 8:
                        break
                    key, n = struct.unpack("<4sI", item)
                    if n > end - f.tell():
                        break
                    if key in (b"ICMT", b"IKEY", b"INAM"):
                        fields.add(f.read(n).rstrip(b"\0").decode("utf8", "ignore"))
                    else:
                        f.seek(n, 1)
                    f.seek(n % 2, 1)
            elif kind == b"iXML" and size < 1048576:
                try:
                    tree = ET.fromstring(f.read(size).rstrip(b"\0"))
                    for node in tree.iter():
                        if node.tag.upper() in ("BWF_DESCRIPTION", "DESCRIPTION", "KEYWORDS", "CATID") and node.text:
                            fields.add(node.text)
                except ET.ParseError:
                    pass
            f.seek(end)
    return " ".join(sorted(fields)).strip()


def measure(path):
    digest = hashlib.sha256()
    envelopes = []
    with sf.SoundFile(path) as audio:
        rate = audio.samplerate
        step = round(rate * .005)
        length = step * 8
        window = np.hanning(length).astype("float32")
        power = np.zeros(length // 2 + 1)
        digest.update(struct.pack("<II", rate, audio.channels))
        for data in audio.blocks(blocksize=length * 64, dtype="float32", always_2d=True):
            digest.update(data.tobytes())
            if not np.isfinite(data).all():
                raise ValueError(path)
            if len(data) % length:
                data = np.pad(data, ((0, -len(data) % length), (0, 0)))
            envelopes.append(np.mean(data.reshape(-1, step * audio.channels)**2, axis=1))
            frames = data.T.reshape(-1, length)
            spectrum = np.fft.rfft(frames * window)
            power += np.sum(abs(spectrum)**2, axis=0)
    env = np.sqrt(np.concatenate(envelopes))
    peak = float(env.max())
    env /= max(peak, 1e-12)
    t = np.flatnonzero(env >= .02)
    start, stop = (int(t[0]), int(t[-1])+1) if t.size else (0, 0)
    strongest = int(env.argmax())
    freq = np.fft.rfftfreq(length, 1 / rate)
    power[0] = 0
    power /= max(power.sum(), 1e-20)
    attacks = np.flatnonzero((env > .25) & (np.maximum.reduce([np.roll(env, i) for i in range(2, 9)]) < .12))
    return dict(pcm=digest.hexdigest(), meta=descriptions(path), peak=peak, start=start,
                duration=(stop-start)*.005, attack=(strongest-start)*.005,
                low=float(power[freq <= 160].sum()), centroid=float(power @ freq),
                high=float(power[freq > 3000].sum()), hits=int(np.sum(np.diff(attacks) > 15)+bool(attacks.size)),
                decay=(stop-strongest)*.005, early=float(env[start:start+10].max(initial=0)))


def analyse():
    previous = json.loads(cache.read_text("utf8")) if cache.exists() else {}
    def read(path):
        key = path.relative_to(root).as_posix()
        stat = path.stat()
        stamp = [stat.st_size, stat.st_mtime_ns]
        old = previous.get(key, {})
        return key, old if old.get("stamp") == stamp else dict(stamp=stamp, **measure(path))
    paths = sorted(p for p in root.rglob("*.wav") if not p.name.startswith("._")
                   and p.parent.name != "Retro Hollywood" and "Shooter Reflections" not in p.parts)
    with ThreadPoolExecutor(4) as threads:
        rows = dict(threads.map(read, paths))
    cache.write_text(json.dumps(rows), "utf8")
    print(len(rows), "WAVs,", len({v["pcm"] for v in rows.values()}), "unique waveforms")
    return rows


def classify(key, m):
    p = Path(key)
    if key.startswith("13_IMPULSE_RESPONSES/"):
        return {"ir"}
    if not m["peak"]:
        return {"silent"}
    name = p.stem.split("_Ocular Sounds")[0].split("_SKII_")[0]
    text = re.sub(r"(?<=[a-z])(?=[A-Z])", " ", name).lower()
    text = re.sub(r"[_,-]+", " ", text)
    meta = m["meta"].lower().split("_ocular sounds")[0]
    desc = text + " " + meta
    tags = set()
    def has(pattern):
        return re.search(pattern, desc) is not None
    def tag(label, pattern):
        if has(pattern):
            tags.add(label)
    if key.startswith("14_RETRO/"):
        tags.add("retro")
    if key.startswith("03_PROJECTILES/Bullet Passbys/"):
        tags.add("bullets")
    if "SciFi Weapons/" in key or key.startswith("06_SCIFI/Weapons/"):
        tags.add("scifi")
    tag("8bit", r"\b8 ?bit")
    tag("scifi", r"sci ?fi|sciweap|sciship|scidoor|ambsci|laser|lazer|robot|robt|futuristic|plasma")
    tag("pistol", r"pistol|handgun|hand gun|revolver|glock|beretta|baretta|cz ?75|gunpis|colt 1911")
    tag("rifle", r"rifles?\b|gunrif|\b(ak ?(47|74)|m4(a1)?|m16|hk ?416|dragunov|winchester|sniper)\b")
    tag("shotgun", r"shotgun|shot gun|12 gauge|\bspas\b")
    tag("ricochet", r"ricochet")
    tag("shell", r"shell drop|casing|bullet.{0,6}shell|cartridge")
    tag("mech", r"gunmech|mechan|servo|hydraulic|pneumatic|mechgear|cocking|reload|bolt|magazine|ratchet|trigger|gears?|_foley|clockmech|robtmvmt|toolpowr|machind")
    if "Gun Foley/" in key:
        tags.add("mech")
    if not tags & {"bullets", "shell"} and not has(r"impact gun|glue gun|heat gun|spray gun|nail gun") and (
        tags & {"pistol", "rifle", "shotgun"} or
        has(r"\bguns?\b|gunshot|machinegun|sciweap|\b(mp5|mac ?10|minimi|gpmg)\b") or
        key.startswith("06_SCIFI/Weapons/")
    ):
        tags.add("firearms")
    if "firearms" in tags:
        tag("burst", r"burst|rapid fire|automatic|machine gun")
        tag("single", r"single|one ?shot")
        tag("near", r"\b(near|close)\b")
        tag("mid", r"\bmid\b")
        tag("far", r"\b(far|distant|distance)\b")
        tag("indoor", r"indoor|office|stair|interior|hangar|small room")
        tag("outdoor", r"outdoor|exterior|canyon|forest")
        tag("suppressed", r"silenced|suppressed|silencer")
    tag("emf", r"elecemf|\bemf\b|electro ?magnetic|magnetic field")
    tag("energy", r"electric|electro|laser|lazer|energy|plasma|tesla|magic|spell|magspel|voltage|short circuit|charge up|zap")
    if "emf" in tags:
        tags.add("energy")
    tag("metal", r"metal|steel|iron|brass")
    tag("explosion", r"explosion|expldsgn|grenade|detonat")
    tag("whoosh", r"whoosh|swoosh|swish|whsh|pass ?by|fly ?by|passing by")
    if "Gun Foley/" not in key:
        tag("impact", r"impt|\bimpacts?\b|smash|\bpunch\b|slam|\bhits?\b|thud")
    tag("kick", r"\bkick\b|bass drum")
    if has(r"vocal|kickstart|kick down|kicking|kick it|footstep"):
        tags.discard("kick")
    tag("texture", r"texture|drone|dsgndron|static|ambience|ambient|noise|glitch|dsgnbram|dsgnrythm|dsgnrmbl")
    tag("foley", r"foley|cloth|footstep|mvmt|object|gore|wood|\brocks?\b|stone|toy|\bdoors?\b|equipment|glass|food|vegetation|movement|fabric")
    tag("ui", r"uimisc|uiclick|uiglit|gamecas|user interface|beep")
    tag("air", r"airbrst|airhiss|steam|air burst|\bwind\b")
    tag("water", r"watr|water|\brain\b|droplet|bubble|splash")
    tag("fire", r"fireturb|firetrch|firemisc|flames?|fireworks?")
    tag("organic", r"bird|anml|animal|wings|human|voice|crowd|gore|vocal")
    tag("riser", r"dsgnrise|riser|charge up|charging")
    tag("ambience", r"\bamb[a-z]{3,}|atmosphere")
    if m["low"] > .42:
        tags.add("bass")
    if m["high"] > .32:
        tags.add("bright")
    if m["duration"] < .35:
        tags.add("short")
    if m["duration"] > 3:
        tags.add("long")
    if m["hits"] >= 3:
        tags.add("multi")
    if m["attack"] <= .05 and m["early"] >= .6:
        tags.add("onset")
        if m["duration"] < .32 and has("low frequency details"):
            tags.add("impact")
    if m["low"] >= .28 and m["duration"] < 3 and m["early"] >= .32 and m["hits"] <= 3 and (
        tags & {"impact", "kick", "explosion"} or
        ("firearms" in tags and not tags & {"mech", "burst"}) or
        has(r"thump|sub bass|bass drop|boom")
    ):
        tags.add("thump")
    if m["early"] >= .2 and m["duration"] >= .09 and (
        tags & {"impact", "kick", "explosion"} or
        ("firearms" in tags and not tags & {"mech", "ricochet"})
    ):
        tags.add("body")
    if re.match(r"DSGNWhsh_Designed Tail \d+", name) and m["decay"] > .3:
        tags.update(("tail", "designed"))
    if not tags - {"long", "short", "bright", "bass", "multi", "onset"}:
        tags.add("other")
    return tags


def reflection(source, start, target):
    x, rate = sf.read(source, always_2d=True)
    step = round(rate * .01)
    x = x[round(start * rate * .005):]
    frames = x[:len(x)//step*step].reshape(-1, step*x.shape[1])
    rms = np.sqrt(np.mean(frames**2, axis=1))
    if len(rms) < 70 or rms.argmax() > 10:
        return False
    rms /= rms.max()
    cut = next((i for i in range(8, 24) if max(rms[i:i+5]) < .4), None)
    if cut is None:
        return False
    tail = rms[cut:]
    head = np.max(tail[:15])
    if head < .018 or max(tail) > head*1.6:
        return False
    noise = np.median(tail[-15:])
    if noise > head*.12:
        return False
    active = np.flatnonzero(tail > max(noise*3, head*.032))
    if len(active) < 35:
        return False
    for i in range(12, len(tail)):
        if tail[i] > max(head*.1, 4*np.median(tail[i-10:i])):
            return False
    y = x[cut*step:(cut+active[-1]+12)*step].copy()
    y[:2*step] *= np.linspace(0, 1, 2*step)[:, None]
    y[-10*step:] *= np.linspace(1, 0, 10*step)[:, None]
    y *= min(8, .5/np.max(np.abs(y)))
    sf.write(target, y, rate, subtype=sf.info(source).subtype)
    return True


def catalog(rows):
    folder = build / "Shooter Reflections"
    folder.mkdir(exist_ok=True)
    index = {}
    seen = {}
    for key, m in sorted(rows.items(), key=lambda row: (row[0].startswith("FOLEY"),row[0])):
        tags = classify(key, m)
        original = seen.setdefault(m["pcm"], key)
        if original != key:
            tags.add("duplicate")
        index[key] = tags
        if not key.startswith("01_FIREARMS/") or tags & {"burst", "mech", "duplicate"}:
            continue
        source = root / key
        if not re.search(r"single shot|pump action shotgun", source.stem, re.I) or "Processed" in source.stem:
            continue
        name = re.sub(r"(?i)\b(single shot |natural )", "", source.name)
        target = folder / ("Reflection - " + name)
        dest = "11_TAILS/Shooter Reflections/" + target.name
        if dest in index:
            raise ValueError(dest)
        if reflection(source, m["start"], target):
            index[dest] = {"acoustic", "tail", "reflection"} | (tags & {
                "near", "mid", "far", "pistol", "shotgun", "rifle", "indoor", "outdoor", "suppressed"})
    with (build / "Catalog.tsv").open("w", encoding="utf8") as output:
        for key, tags in sorted(index.items()):
            original = seen[rows[key]["pcm"]] if "duplicate" in tags else ""
            print(key, " ".join(sorted(tags)), original, sep="\t", file=output)
    print(len(index)-len(rows), "extracted reflections")


def factory_layers():
    folder = build / "Installer" / "Subpresets"
    aliases = {}
    for line in (build / "Catalog.tsv").read_text("utf8").splitlines():
        key, _, original = line.split("\t")
        if original:
            aliases[str(Path(key))] = str(Path(original))
    layers = {}
    seen = set()
    with zipfile.ZipFile(build.parent / "dist/Shooter-02-Factory.zip") as archive:
        samples = {str(Path(p).relative_to("Samples")) for p in archive.namelist() if p.startswith("Samples/")}
        patches = sorted(p for p in archive.namelist() if p.startswith("Presets/") and p.endswith(".krz"))
        for path in patches:
            patch = ET.fromstring(archive.read(path))
            for i, name in enumerate(("Onset", "Body", "Thump", "Tail")):
                prefix = f"L{i}_"
                banks = tuple(f"B{4*i+j}_" for j in range(4))
                layer = ET.Element("ShooterLayer", engine=name)
                if i == 3:
                    layer.set("ir", patch.get("ir", ""))
                for bank in banks:
                    clips = [aliases.get(s, s) for s in patch.get(bank, "").split("|") if s]
                    layer.set(bank, "|".join(clips))
                    layer.set(bank+"Clips", patch.get(bank+"Clips", ""))
                    if len(clips) > 5 or not samples.issuperset(clips):
                        raise ValueError(f"Unresolved playlist in {path}: {bank}")
                params = {prefix+"Gain": "0"}
                for row in patch.findall("PARAM"):
                    key = row.attrib["id"]
                    if key in (prefix+"Mute", prefix+"Solo"):
                        continue
                    if key.startswith((prefix, *banks)) or (i == 3 and key == "TailDuck"):
                        params[key] = row.attrib["value"]
                if not any(layer.get(b) for b in banks) and not layer.get("ir") and not float(params.get(prefix+"Synth", 0)):
                    continue
                if layer.get("ir") and layer.get("ir") not in samples:
                    raise ValueError(f"Unresolved impulse response in {path}")
                for key, value in sorted(params.items()):
                    ET.SubElement(layer, "PARAM", id=key, value=value)
                data = ET.tostring(layer, encoding="utf-8")
                if data not in seen:
                    seen.add(data)
                    layers[folder / name / (Path(path).stem + ".krzl")] = data
    if len(patches) != 19 or len(layers) != 64 or set(folder.rglob("*.krzl")) - layers.keys():
        raise ValueError("Unexpected Factory V2 content; check the archive and installer staging folder")
    for path, data in layers.items():
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
    print(len(layers), "factory sub-presets")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--factory", action="store_true", help="Stage sub-presets from the private Factory V2 ZIP")
    args = parser.parse_args()
    build.mkdir(exist_ok=True)
    if args.factory:
        factory_layers()
    else:
        catalog(analyse())
