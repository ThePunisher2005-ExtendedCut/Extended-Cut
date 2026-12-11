#!/usr/bin/env python3
"""
punisher_textures.py - which textures make up the Punisher (trench coat and T-shirt model, plus any other
Punisher model in the game files), read straight from the model files themselves.

    $PY punisher_textures.py "$GAME"            (writes "Punisher textures" next to this script)
    $PY punisher_textures.py "$GAME" OUTFOLDER

For every Punisher model (punisher_trenchcoat.rxc, punisher_tshirt.rxc, punisher_*.rxc ...):
  - every texture name the model file refers to,
  - its size and format, and whether it is one the costume manager already handles (trench 01-12 / T-shirt 01-13)
    or one you did not know about (hair, eyes, teeth, holster ...),
  - a PNG of each texture (the ORIGINAL picture, also when a costume already replaced it in that level).
Nothing in the game is changed.
"""
import os, sys, re, json, base64, struct
HERE = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, HERE)
from install_patch import parse_vpp, inner
from install_textures import bank_dir, tname
import costume_manager as cm


def texture_bytes(fmt, w, h):
    return {0x0F: w * h, 0x0E: w * h, 0x0C: w * h // 2, 0x07: w * h * 4}.get(fmt)


def to_png(data, fmt, w, h, path):
    from PIL import Image
    try:
        if fmt in (0x0F, 0x0E): im = Image.frombytes("RGBA", (w, h), bytes(data[:w * h]), "bcn", 3 if fmt == 0x0F else 2)
        elif fmt == 0x0C: im = Image.frombytes("RGBA", (w, h), bytes(data[:w * h // 2]), "bcn", 1)
        elif fmt == 0x07: im = Image.frombytes("RGBA", (w, h), bytes(data[:w * h * 4]), "raw", "BGRA")
        else: return False
        im.save(path); return True
    except Exception:
        return False


def banks_of(d, ents):
    """{texture name: (bank, w, h, fmt, data)} for all texture banks of an archive"""
    out = {}
    for e in ents:
        if not e["name"].lower().endswith((".ceg", ".peg")): continue
        b = inner(d, e)
        if b[:4] != b"GEKV": continue
        n, ent = bank_dir(b)
        for off, w, h, fm, raw in ent:
            nm = tname(raw); fmt = fm[0]
            size = texture_bytes(fmt, w, h)
            out.setdefault(nm, (e["name"], w, h, fmt, b[off:off + size] if size else b""))
    return out


# v1.5 (Dec 1 2026): "Save the game's own outfits" - the four Punisher outfits as the RETAIL pictures (from the player's own
# level files, the original even if a costume replaced it there), saved into <library>/Game outfits/ - NOT into Parts.
# Inside, the folders are named like the Parts folders, so a picture can be copied into Parts and used in a kit.
# Prison and jungle use the T-shirt's layout piece for piece (same numbers, checked side by side Dec 1), so their pictures
# sit with the T-shirt pieces and work on the T-shirt in any mission. Never overwrites a file.
GAME_OUTFITS = (   # (style name, model file, texture name pattern, level file it is read from first, part model)
    ("T-shirt - Retail", "punisher_tshirt.rxc", "pun_tshirt_%02d.tga", "apart1", "tshirt"),
    ("Trench Coat - Retail", "punisher_trenchcoat.rxc", "punps2_trench%02d.tga", "bar1", "trench"),
    ("Prison - Retail", "punisher_prison.rxc", "pun_prison_%02d.tga", "intera", "tshirt"),
    ("Jungle - Retail", "punisher_jungle.rxc", "puntjungle_%02d.tga", "jungle0", "tshirt"),
)
JUNGLE_GEAR = ("punjunglev_01.tga", "punjunglev_04.tga")       # the jungle model's own extra pieces (no T-shirt slot)


def _model_banks(g, model, first):
    """(level stem, {texture: (bank, w, h, fmt, data)}) for the level that carries this Punisher model, originals restored"""
    stems = sorted(g.archives, key=lambda s: (s.lower() != first, s.lower()))
    for stem in stems:
        try:
            d = open(g.archives[stem], "rb").read(); c, t, ents, _ = parse_vpp(d)
        except Exception:
            continue
        if not any(e["name"].lower() == model for e in ents): continue
        banks = banks_of(d, ents)
        up = os.path.join(g.cdir, "undo", stem + ".json"); undo = json.load(open(up)) if os.path.isfile(up) else {}
        for nm, (bank, w, h, fmt, data) in list(banks.items()):
            o = undo.get(bank + "|" + nm)
            if o: banks[nm] = (bank, o["w"], o["h"], fmt, base64.b64decode(o["data"]))     # the original, before any costume
        return stem, banks
    return None, {}


def _outfit_dest(parts, root, model, n):
    """where texture n of this model goes: (folder, multi) - the matching Parts folder name, else the launcher's own name"""
    for f, inf in parts.items():
        if (model, n) in inf["slots"] or ("both", n) in inf["slots"]:
            return os.path.join(root, f), len(inf["slots"]) > 1
    return os.path.join(root, "%s (%s)" % (cm.slot_label(model, n), cm.slot_code(model, n))), False


def export_game_outfits(g, dest=None):
    """the four outfits' retail pictures -> <library>/Game outfits (or dest); returns the number of pictures written"""
    root = dest or os.path.join(g.lib, "Game outfits")
    parts = cm.list_parts(g); made = skipped = 0
    for style, model, pat, first, pmodel in GAME_OUTFITS:
        stem, banks = _model_banks(g, model, first)
        if not stem:
            cm.say("  %s: %s is not in your game files - skipped" % (style, model)); continue
        got = 0
        for n in cm.OK_NUMBERS:
            src = banks.get(pat % n)
            if not src: continue
            bank, w, h, fmt, data = src
            folder, multi = _outfit_dest(parts, root, pmodel, n)
            # a style FOLDER may not be called "Trench Coat - ..." (the library scan would read it as a costume): "Trench Coat Retail"
            path = os.path.join(folder, style.replace(" - ", " "), "%02d.png" % n) if multi else os.path.join(folder, style + ".png")
            if os.path.exists(path): skipped += 1; continue
            os.makedirs(os.path.dirname(path), exist_ok=True)
            if to_png(data, fmt, w, h, path): made += 1; got += 1
        if style.startswith("Jungle"):
            for nm in JUNGLE_GEAR:
                src = banks.get(nm)
                if not src: continue
                bank, w, h, fmt, data = src
                path = os.path.join(root, "_Jungle gear (jungle model only)", os.path.splitext(nm)[0] + ".png")
                if os.path.exists(path): skipped += 1; continue
                os.makedirs(os.path.dirname(path), exist_ok=True)
                if to_png(data, fmt, w, h, path): made += 1; got += 1
        cm.say("  %s: %d pictures (from %s)" % (style, got, stem))
    if made:
        open(os.path.join(root, "README.txt"), "w", encoding="utf-8").write(
            "GAME OUTFITS - the game's own Punisher outfits, saved from your game files by the Costume Launcher.\n"
            "These pictures are NOT used by the launcher or the game from here. The folders are named like the Parts\n"
            "folders: copy a picture into the Parts folder of the same name to use it in a kit.\n\n"
            "  T-shirt - Retail / Trench Coat - Retail   the two outfits the costumes go on.\n"
            "  Prison - Retail / Jungle - Retail         the prison and jungle outfits. They use the T-shirt's layout piece\n"
            "                                            for piece, so they work as T-shirt parts in any mission. Prison has\n"
            "                                            no strap (t06) and no hair (12) picture of its own - keep the T-shirt's.\n"
            "  _Jungle gear (jungle model only)          extra pieces only the jungle model has - for reference.\n\n"
            "Pictures are the game's own size. Never share them: they come from the game.\n")
    cm.say("Game outfits: %d pictures saved to %s%s." % (made, root, (", %d already there (not changed)" % skipped) if skipped else ""))
    return made


def main():
    if len(sys.argv) < 2: raise SystemExit(__doc__)
    if len(sys.argv) > 2 and sys.argv[2] == "outfits":                 # v1.5: punisher_textures.py "$GAME" outfits [folder]
        export_game_outfits(cm.Game(sys.argv[1]), sys.argv[3] if len(sys.argv) > 3 else None); return
    game = sys.argv[1]; out_dir = sys.argv[2] if len(sys.argv) > 2 else os.path.join(HERE, "Punisher textures")
    g = cm.Game(game); os.makedirs(out_dir, exist_ok=True)
    known = {}
    for kind, (rxc, pat) in cm.SETS.items():
        for n in cm.OK_NUMBERS: known[(pat % n).lower()] = "%s %02d (the costume manager handles it)" % ("trench coat" if kind == "trench" else "T-shirt", n)
    found_models = {}                              # model file name -> (level, archive bytes, entries)
    for stem in sorted(g.archives):
        try:
            d = open(g.archives[stem], "rb").read(); c, t, ents, _ = parse_vpp(d)
        except Exception:
            continue
        for e in ents:
            nm = e["name"].lower()
            if nm.endswith(".rxc") and "punisher" in nm and nm not in found_models:
                found_models[nm] = (stem, d, ents, e)
    if not found_models: raise SystemExit("No Punisher model found in %s" % game)
    # global banks (misc / mini) for textures a level does not carry itself
    glob = {}
    for nm in ("misc", "mini"):
        p = g.archives.get(nm)
        if p:
            try: d = open(p, "rb").read(); c, t, ents, _ = parse_vpp(d); glob.update(banks_of(d, ents))
            except Exception: pass
    report = []
    for model, (stem, d, ents, e) in sorted(found_models.items()):
        body = inner(d, e).lower()
        banks = banks_of(d, ents)
        up = os.path.join(g.cdir, "undo", stem + ".json"); undo = json.load(open(up)) if os.path.isfile(up) else {}
        names = set(re.findall(rb"[a-z0-9_\-]+\.(?:tga|vbm|dds)", body))
        names = sorted(n.decode() for n in names)
        # plus any bank texture whose name (without .tga) appears in the model
        for nm in banks:
            if nm not in names and nm.rsplit(".", 1)[0].encode() in body: names.append(nm)
        mdir = os.path.join(out_dir, os.path.splitext(model)[0]); os.makedirs(mdir, exist_ok=True)
        report.append("=" * 78); report.append("%s   (read from level file %s)   %d textures" % (model, stem, len(names))); report.append("=" * 78)
        new = 0
        for nm in names:
            src = banks.get(nm); where = "level"
            if not src and nm in glob: src = glob[nm]; where = "misc/mini (always loaded)"
            note = known.get(nm, "NOT handled yet")
            if note.startswith("NOT"): new += 1
            if not src:
                report.append("  %-26s  (not in this level's banks)   %s" % (nm, note)); continue
            bank, w, h, fmt, data = src
            o = undo.get(bank + "|" + nm)
            if o: data = base64.b64decode(o["data"]); w, h = o["w"], o["h"]           # the original, before any costume
            ok = to_png(data, fmt, w, h, os.path.join(mdir, os.path.splitext(nm)[0] + ".png"))
            report.append("  %-26s %4dx%-4d fmt %02X  %-14s %s%s%s" % (nm, w, h, fmt, bank, note, "" if ok else "  (no preview)",
                                                                       "" if where == "level" else "  [" + where + "]"))
        report.append("  -> %d of them are not handled by the costume manager yet" % new); report.append("")
    txt = "\n".join(report); print(txt)
    open(os.path.join(out_dir, "Punisher textures.txt"), "w", encoding="utf-8").write(txt + "\n")
    print("\nPictures and this list are in: %s" % out_dir)


if __name__ == "__main__":
    main()
