#!/usr/bin/env python3
"""Refresh the offline English name/action table. No network during builds or play."""
import csv
import gzip
import html
import json
from pathlib import Path
import re
import time
import unicodedata
from urllib.request import Request, urlopen

ROOT = Path(__file__).resolve().parents[1]
API = "https://api.scryfall.com/"
WIKI = "https://mtg.wiki/page/Counter_(marker)/Full_List"
FORGE = "https://raw.githubusercontent.com/Card-Forge/forge/master/forge-game/src/main/java/forge/game/card/CounterEnumType.java"
AGENT = "mtg-tracker/1.0 (offline vocabulary refresh)"
entries = {}


def fetch(url):
    time.sleep(0.15)
    request = Request(url, headers={"User-Agent": AGENT,
                                    "Accept": "application/json" if url.startswith(API) else "*/*"})
    with urlopen(request, timeout=60) as response:
        return response.read().decode()


def add(raw, *roles):
    raw = raw.translate(str.maketrans({"’": "'", "−": "-", "Æ": "Ae", "æ": "ae", "—": "-", "–": "-"}))
    name = unicodedata.normalize("NFKD", raw).encode("ascii", "ignore").decode().strip()
    if not name or len(name) >= 80:
        raise ValueError(raw)
    entries.setdefault(name.casefold(), (name, set()))[1].update(roles)


def picker_actions(roles):
    # Token identities belong in the name picker. A namesake counter is
    # available separately when reviewed as a creature counter. Independent
    # ability roles and counters with no token identity keep their usual uses.
    actions = roles - {"TOKEN_IDENTITY"}
    if "TOKEN_IDENTITY" in roles and "CREATURE_COUNTER" not in roles:
        actions.discard("COUNTER")
    return actions


def main():
    with (ROOT / "assets/vocabulary_additions.csv").open(newline="") as source:
        for row in csv.DictReader(source):
            add(row["name"], row["role"])
    for catalog, action in [("keyword-abilities", "ABILITY"), ("ability-words", "ABILITY"),
                            ("keyword-actions", "QUANTITY"), ("creature-types", "CREATURE")]:
        result = json.loads(fetch(API + "catalog/" + catalog))
        assert len(result["data"]) == result["total_values"]
        for name in result["data"]:
            add(name, action)
        print(catalog, result["total_values"])
    subtypes = {n for n, flags in entries.values() if "CREATURE" in flags}
    meta = json.loads(fetch(API + "bulk-data/oracle-cards"))
    print("Oracle snapshot", meta["updated_at"])
    request = Request(meta["jsonl_download_uri"], headers={"User-Agent": AGENT, "Accept": "*/*"})
    total = 0
    related_faces = set()
    with urlopen(request, timeout=90) as response, gzip.GzipFile(fileobj=response) as records:
        for line in records:
            card = json.loads(line)
            total += 1
            for part in card.get("all_parts", []):
                if part["component"] == "token":
                    names = part["name"].split(" // ")
                    lines = part.get("type_line", "").split(" // ")
                    for i, name in enumerate(names):
                        types = lines[min(i, len(lines)-1)].split(" — ")[0].split()
                        add(name, "TOKEN_IDENTITY", "CREATURE" if "Creature" in types else "QUANTITY")
                        related_faces.add(name)
            for face in card.get("card_faces") or [card]:
                types = set(face.get("type_line", card.get("type_line", "")).split(" — ")[0].split())
                if types & {"Token", "Emblem", "Dungeon"} or (
                    card["layout"] in {"token", "double_faced_token"} and "Creature" in types
                ):
                    roles = ["CREATURE" if "Creature" in types else "QUANTITY"]
                    if "Token" in types or card["layout"] in {"token", "double_faced_token"}:
                        roles.append("TOKEN_IDENTITY")
                    add(face["name"], *roles)
                text = face.get("oracle_text", "")
                # Named tokens without a corresponding printed token card.
                for m in re.finditer(r"""(\w+) token named ([A-Z][\w'’-]*(?: (?:of |the )*[A-Z][\w'’-]*)*)""", text):
                    add(m[2], "TOKEN_IDENTITY", "CREATURE" if m[1] == "creature" else "QUANTITY")
                for m in re.finditer(r"((?:[\w'-]+ )+?)(?:artifact |enchantment )?creature tokens?\b", text):
                    group = []
                    for word in reversed(m[1].split()):
                        if word not in subtypes:
                            break
                        group.insert(0, word)
                    if group:
                        add(" ".join(group), "TOKEN_IDENTITY", "CREATURE")
    wiki = fetch(WIKI)
    headings = re.findall(r"<h[234]\b[^>]*>(.*?)</h[234]>", wiki, re.S)
    found = 0
    for heading in headings:
        label = html.unescape(re.sub("<[^>]+>", "", heading)).strip()
        if not label.lower().endswith(" counter"):
            continue
        name = label[:-8]
        if name == "Keyword" or "±" in name:
            continue
        add("Chorus" if name == "Chrous" else name, "COUNTER")
        found += 1
    if found < 200:
        raise ValueError("Counter list format changed")
    forge = re.findall(r'^\s*([A-Z][A-Z0-9_]*)\s*\("([^"]+)",\s*("?)', fetch(FORGE), re.M)
    if len(forge) < 180:
        raise ValueError("Forge enum format changed")
    for enum, first, second_string in forge:
        name = first if second_string else enum.capitalize()
        add(name[:1].upper() + name[1:], "COUNTER")
    # Free-form Oracle text mentions counters on players, spells and cards in exile
    # alongside creatures. Keep reviewed battlefield applicability as catalog data.
    with (ROOT / "assets/creature_markers.csv").open(newline="") as source:
        for row in csv.DictReader(source):
            name, origin = row["name"], row["origin"]
            if origin not in {"ABILITY", "COUNTER"} or origin not in entries[name.casefold()][1]:
                raise ValueError(f"Unknown creature marker origin: {name} ({origin})")
            add(name, "CREATURE_" + origin)
    # A printed numeric parameter (Absorb N) is distinct from a cost (Ward [cost])
    # or the quantity of physical counters. See CR 207.2c and the keyword rules in 702.
    with (ROOT / "assets/ability_parameters.csv").open(newline="") as source:
        for row in csv.DictReader(source):
            name, number = row["name"], row["number"]
            entry = entries.get(name.casefold())
            if not entry or "ABILITY" not in entry[1] or number not in {"required", "optional"}:
                raise ValueError(f"Unknown ability parameter: {name} ({number})")
            add(name, "ABILITY_NUMBER")
            if number == "optional":
                add(name, "ABILITY_OPTIONAL_NUMBER")
    ordered = sorted(entries.values(), key=lambda e: e[0].casefold())
    rows = ["// Generated by tools/update_vocabulary.py. Rebuilds use this offline snapshot.",
            "// Scryfall Oracle snapshot " + meta["updated_at"] + "."]
    for name, roles in ordered:
        actions = picker_actions(roles)
        flags = " | ".join("VOC_" + a for a in sorted(actions))
        rows.append("    {" + json.dumps(name) + ", " + flags + "},")
    output = ROOT / "main/vocabulary.inc"
    temporary = output.with_suffix(".tmp")
    temporary.write_text("\n".join(rows) + "\n")
    temporary.replace(output)
    print(f"{total} Scryfall records, {len(related_faces)} distinct linked token face names, {found} counter headings, {len(forge)} Forge entries")
    print(len(ordered), "distinct names;", {a: sum(a in picker_actions(roles) for _, roles in ordered)
          for a in ("COUNTER", "QUANTITY", "CREATURE", "ABILITY")})


if __name__ == "__main__":
    main()

