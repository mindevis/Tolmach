"""Diff display strings between the original USSEP 4.4.0 plugin and a Russian build.

Reads the two ESP files, walks records, and writes a Tolmach schema-1 package
containing only strings that actually changed. Voice files and the plugins
themselves are not copied.
"""

from __future__ import annotations

import json
import struct
import sys
import zlib
from collections import Counter
from pathlib import Path

COMPRESSED = 0x00040000
TARGET = "Unofficial Skyrim Special Edition Patch.esp"

SKIP_SIGS = {
    "EDID",
    "MAST",
    "MODL",
    "MOD2",
    "MOD3",
    "MOD4",
    "MOD5",
    "MODT",
    "MODS",
    "ICON",
    "ICO2",
    "MICO",
    "MIC2",
    "NAM0",
    "NAM2",  # INFO translator notes, not spoken text
}


def u16(buf: bytes, off: int) -> int:
    return struct.unpack_from("<H", buf, off)[0]


def u32(buf: bytes, off: int) -> int:
    return struct.unpack_from("<I", buf, off)[0]


def decode_text(raw: bytes) -> str | None:
    if len(raw) < 2 or raw[-1] != 0 or b"\x00" in raw[:-1]:
        return None
    body = raw[:-1]
    if not body:
        return None
    try:
        text = body.decode("utf-8")
    except UnicodeDecodeError:
        try:
            text = body.decode("cp1251")
        except UnicodeDecodeError:
            return None
    if any(ord(ch) < 32 and ch not in "\t\n\r" for ch in text):
        return None
    printable = sum(ch.isprintable() or ch in "\t\n\r" for ch in text)
    if printable / len(text) < 0.9:
        return None
    lowered = text.lower()
    if any(token in lowered for token in (".nif", ".dds", ".fuz", ".lip", ".wav", ".hkx", ".tri")):
        return None
    if "\\" in text or "/" in text:
        return None
    return text.replace("\r\n", "\n").replace("\r", "\n")


def subrecords(payload: bytes) -> list[tuple[str, bytes]]:
    found: list[tuple[str, bytes]] = []
    pos = 0
    pending: int | None = None
    limit = len(payload)
    while pos + 6 <= limit:
        sig = payload[pos : pos + 4].decode("latin1")
        size = u16(payload, pos + 4)
        pos += 6
        if sig == "XXXX":
            if size >= 4 and pos + 4 <= limit:
                pending = u32(payload, pos)
            pos += size
            continue
        if pending is not None:
            size = pending
            pending = None
        if pos + size > limit:
            break
        found.append((sig, payload[pos : pos + size]))
        pos += size
    return found


def masters_of(payload: bytes) -> list[str]:
    names: list[str] = []
    for sig, body in subrecords(payload):
        if sig == "MAST":
            name = decode_text(body)
            if name:
                names.append(name)
    return names


def record_strings(record_type: str, payload: bytes) -> list[tuple[str, int, str]]:
    indexed: list[tuple[str, int, str]] = []
    counts: Counter[str] = Counter()
    edid = ""
    for sig, body in subrecords(payload):
        if sig == "EDID":
            edid = decode_text(body) or ""
            continue
        if sig in SKIP_SIGS:
            continue
        if sig == "DATA" and not (record_type == "GMST" and edid.startswith("s")):
            continue
        if sig not in {"FULL", "DESC", "NAM1", "NNAM", "CNAM", "ITXT", "RNAM", "DATA"}:
            continue
        if sig == "NAM1" and record_type != "INFO":
            continue
        if sig == "NNAM" and record_type != "QUST":
            continue
        if sig == "CNAM" and record_type not in {"QUST", "BOOK"}:
            continue
        if sig == "ITXT" and record_type != "MESG":
            continue
        if sig == "RNAM" and record_type not in {"ACTI", "DIAL", "INFO"}:
            continue
        if sig == "DESC" and record_type not in {
            "BOOK",
            "MESG",
            "PERK",
            "SPEL",
            "ENCH",
            "SCRL",
            "LSCR",
            "ALCH",
            "WEAP",
            "ARMO",
            "AMMO",
            "QUST",
            "MGEF",
            "FACT",
            "RACE",
            "NPC_",
        }:
            continue
        text = decode_text(body)
        if text is None:
            continue
        index = counts[sig]
        counts[sig] += 1
        indexed.append((sig, index, text))
    return indexed


def load_plugin(path: Path) -> tuple[list[str], dict[int, tuple[str, list[tuple[str, int, str]]]], Counter]:
    data = path.read_bytes()
    records: dict[int, tuple[str, list[tuple[str, int, str]]]] = {}
    stats: Counter = Counter()
    masters: list[str] = []

    def walk(start: int, end: int) -> None:
        pos = start
        while pos + 24 <= end:
            sig = data[pos : pos + 4].decode("latin1")
            size = u32(data, pos + 4)
            if sig == "GRUP":
                group_end = pos + size
                if size < 24 or group_end > end:
                    stats["bad-grup"] += 1
                    return
                walk(pos + 24, group_end)
                pos = group_end
                continue
            flags = u32(data, pos + 8)
            form_id = u32(data, pos + 12)
            payload_end = pos + 24 + size
            if payload_end > len(data):
                stats["truncated-record"] += 1
                return
            payload = data[pos + 24 : payload_end]
            pos = payload_end
            if flags & COMPRESSED:
                if len(payload) < 4:
                    stats["bad-compression"] += 1
                    continue
                try:
                    payload = zlib.decompress(payload[4:])
                except zlib.error:
                    stats["bad-compression"] += 1
                    continue
            stats["records"] += 1
            if sig == "TES4" and not masters:
                masters.extend(masters_of(payload))
                continue
            if form_id == 0:
                continue
            strings = record_strings(sig, payload)
            if strings:
                records[form_id] = (sig, strings)
                stats["records-with-text"] += 1

    walk(0, len(data))
    return masters, records, stats


def owner_of(form_id: int, masters: list[str]) -> tuple[str, str] | None:
    index = form_id >> 24
    local = form_id & 0x00FFFFFF
    if index < len(masters):
        owner = masters[index]
    elif index == len(masters):
        owner = TARGET
    else:
        return None
    return owner, f"{local:06X}"


def main() -> int:
    original = Path(r"C:\Users\minde\Tolmach\tmp\ussep\original\unofficial skyrim special edition patch.esp")
    translated = Path(r"C:\Users\minde\Tolmach\tmp\ussep\ru\unofficial skyrim special edition patch.esp")
    out = Path(r"C:\Users\minde\Tolmach\dist\ussep-ru-4.4.0.json")
    report = Path(r"C:\Users\minde\Tolmach\dist\ussep-ru-4.4.0.txt")
    out.parent.mkdir(parents=True, exist_ok=True)

    orig_masters, orig_records, orig_stats = load_plugin(original)
    ru_masters, ru_records, ru_stats = load_plugin(translated)
    print("original masters", len(orig_masters), orig_masters)
    print("russian masters", len(ru_masters), ru_masters)
    print("original stats", dict(orig_stats))
    print("russian stats", dict(ru_stats))

    entries = []
    only_ru = 0
    only_orig = 0
    same = 0
    bad_owner = 0
    by_field: Counter = Counter()
    by_type: Counter = Counter()
    samples: list[str] = []

    for form_id, (record_type, ru_strings) in ru_records.items():
        orig = orig_records.get(form_id)
        if orig is None:
            only_ru += 1
            continue
        orig_type, orig_strings = orig
        if orig_type != record_type:
            continue
        orig_map = {(sig, index): text for sig, index, text in orig_strings}
        for sig, index, translation in ru_strings:
            source = orig_map.get((sig, index))
            if source is None:
                only_ru += 1
                continue
            if source == translation:
                same += 1
                continue
            owned = owner_of(form_id, orig_masters)
            if owned is None:
                bad_owner += 1
                continue
            owner, local = owned
            entries.append(
                {
                    "ownerPlugin": owner,
                    "localFormId": local,
                    "targetPlugin": TARGET,
                    "recordType": record_type,
                    "field": sig,
                    "index": index,
                    "source": source,
                    "translation": translation,
                }
            )
            by_field[sig] += 1
            by_type[record_type] += 1
            if len(samples) < 8:
                samples.append(f"{record_type} {owner}:{local} {sig}[{index}]\n  EN: {source[:180]}\n  RU: {translation[:180]}")

    for form_id in orig_records:
        if form_id not in ru_records:
            only_orig += 1

    entries.sort(key=lambda item: (item["ownerPlugin"], item["localFormId"], item["recordType"], item["field"], item["index"]))
    package = {
        "schema": 1,
        "id": "ussep-ru-4.4.0",
        "name": "USSEP — русский текст 4.4.0",
        "author": "собрано из USSEP RU Voice 4.4.0",
        "language": "ru",
        "version": "4.4.0",
        "minTolmach": "0.1.0",
        "targetPlugin": TARGET,
        "entries": entries,
    }
    out.write_text(json.dumps(package, ensure_ascii=False, indent=2), encoding="utf-8")
    lines = [
        f"entries {len(entries)}",
        f"unchanged text fields {same}",
        f"text only in russian plugin {only_ru}",
        f"records only in original {only_orig}",
        f"unresolved owner {bad_owner}",
        "by field " + ", ".join(f"{key}={by_field[key]}" for key in sorted(by_field)),
        "by record " + ", ".join(f"{key}={by_type[key]}" for key in sorted(by_type)),
        "",
        *samples,
    ]
    report.write_text("\n".join(lines), encoding="utf-8")
    print("\n".join(lines[:8]))
    print("wrote", out, "bytes", out.stat().st_size)
    return 0


if __name__ == "__main__":
    sys.exit(main())
