#!/usr/bin/env python3
"""ToDoHelper 自维护词库制作工具：将常见开源词库转换为标准 .jsonl 词书。

支持输入格式（自动识别）：
  1. ECDICT CSV (word,phonetic,definition,translation,...)
  2. kajweb/dict JSON / JSONL (headWord + content.word.content.trans/sentence)
  3. 通用 CSV / TSV (spelling,phonetic,meaning,example,example_cn,note)
  4. 旧版 ToDoHelper JSON ({"name":..., "words":[...]})

用法示例：
  python tools/build_wordbook.py --in ecdict.csv --out cet6.jsonl --title "大学英语六级" --tag cet6
  python tools/build_wordbook.py --in words.csv --out mybook.jsonl --title "自定义词书"
  python tools/build_wordbook.py --in cet6.jsonl --upload http://192.168.1.50 --name cet6 --activate
"""

from __future__ import annotations

import argparse
import csv
import json
import os
import re
import sys
import urllib.request
from pathlib import Path
from typing import Iterable

LIMITS = {
    "spelling": 63,
    "phonetic": 63,
    "meaning": 255,
    "example": 255,
    "example_cn": 255,
    "note": 191,
}


def trim_utf8(text: str, max_bytes: int) -> str:
    s = re.sub(r"\s+", " ", (text or "").replace("\r", " ").replace("\n", " ")).strip()
    raw = s.encode("utf-8")
    if len(raw) <= max_bytes:
        return s
    cut = raw[:max_bytes]
    while cut:
        try:
            return cut.decode("utf-8").rstrip()
        except UnicodeDecodeError:
            cut = cut[:-1]
    return ""


def normalize_entry(raw: dict) -> dict | None:
    sp = trim_utf8(str(raw.get("spelling") or raw.get("word") or ""), LIMITS["spelling"])
    if not sp:
        return None
    out = {
        "spelling": sp,
        "phonetic": trim_utf8(str(raw.get("phonetic") or ""), LIMITS["phonetic"]),
        "meaning": trim_utf8(str(raw.get("meaning") or ""), LIMITS["meaning"]),
        "example": trim_utf8(str(raw.get("example") or ""), LIMITS["example"]),
    }
    ex_cn = trim_utf8(str(raw.get("example_cn") or ""), LIMITS["example_cn"])
    note = trim_utf8(str(raw.get("note") or ""), LIMITS["note"])
    if ex_cn:
        out["example_cn"] = ex_cn
    if note:
        out["note"] = note
    return out


def parse_kajweb_obj(obj: dict) -> dict | None:
    sp = obj.get("headWord") or obj.get("word")
    c = ((obj.get("content") or {}).get("word") or {}).get("content") or {}
    if not sp:
        return None
    ph = c.get("usphone") or c.get("ukphone") or c.get("phone") or ""
    if ph and not ph.startswith("/"):
        ph = f"/{ph}/"
    trans_list = c.get("trans") or []
    meanings = []
    for t in trans_list[:3]:
        pos = (t.get("pos") or "").strip()
        cn = (t.get("tranCn") or "").strip()
        if cn:
            meanings.append(f"{pos}. {cn}" if pos else cn)
    sents = ((c.get("sentence") or {}).get("sentences")) or []
    ex = sents[0].get("sContent", "") if sents else ""
    ex_cn = sents[0].get("sCn", "") if sents else ""
    rem = ((c.get("remMethod") or {}).get("val")) or ""
    return normalize_entry({
        "spelling": sp,
        "phonetic": ph,
        "meaning": "；".join(meanings),
        "example": ex,
        "example_cn": ex_cn,
        "note": rem,
    })


def iter_source(path: Path, tag_filter: str | None) -> Iterable[dict]:
    ext = path.suffix.lower()
    text = path.read_text(encoding="utf-8-sig")

    if ext in (".csv", ".tsv"):
        dialect = csv.excel_tab if ext == ".tsv" else csv.excel
        reader = csv.DictReader(text.splitlines(), dialect=dialect)
        headers = [h.strip().lower() for h in (reader.fieldnames or [])]
        is_ecdict = "word" in headers and "translation" in headers
        for row in reader:
            row_l = {k.strip().lower(): (v or "") for k, v in row.items() if k}
            if is_ecdict:
                if tag_filter:
                    tags = row_l.get("tag", "").split()
                    if tag_filter not in tags:
                        continue
                ph = row_l.get("phonetic", "").strip()
                if ph and not ph.startswith("/"):
                    ph = f"/{ph}/"
                item = normalize_entry({
                    "spelling": row_l.get("word", ""),
                    "phonetic": ph,
                    "meaning": row_l.get("translation", "").replace("\\n", "；"),
                    "example": row_l.get("example", ""),
                    "example_cn": row_l.get("example_cn", ""),
                    "note": row_l.get("exchange", ""),
                })
            else:
                item = normalize_entry({
                    "spelling": row_l.get("spelling") or row_l.get("word") or "",
                    "phonetic": row_l.get("phonetic") or "",
                    "meaning": row_l.get("meaning") or row_l.get("translation") or "",
                    "example": row_l.get("example") or "",
                    "example_cn": row_l.get("example_cn") or "",
                    "note": row_l.get("note") or "",
                })
            if item:
                yield item
        return

    # JSON / JSONL
    stripped = text.strip()
    if stripped.startswith("[") or (stripped.startswith("{") and "\n{" not in stripped[:4096]):
        try:
            doc = json.loads(stripped)
            arr = doc if isinstance(doc, list) else (doc.get("words") or doc.get("items") or [])
            for el in arr:
                if not isinstance(el, dict):
                    continue
                item = parse_kajweb_obj(el) if "headWord" in el else normalize_entry(el)
                if item:
                    yield item
            return
        except json.JSONDecodeError:
            pass

    for line in text.splitlines():
        line = line.strip()
        if not line:
            continue
        try:
            el = json.loads(line)
        except json.JSONDecodeError:
            continue
        if not isinstance(el, dict) or el.get("_meta"):
            continue
        item = parse_kajweb_obj(el) if "headWord" in el else normalize_entry(el)
        if item:
            yield item


def upload_book(jsonl_path: Path, base_url: str, name: str, token: str, activate: bool) -> None:
    data = jsonl_path.read_bytes()
    url = f"{base_url.rstrip('/')}/api/v1/words/books/upload?name={name}&activate={'1' if activate else '0'}"
    req = urllib.request.Request(url, data=data, method="POST")
    req.add_header("Content-Type", "application/x-ndjson")
    if token:
        req.add_header("X-Auth-Token", token)
    with urllib.request.urlopen(req, timeout=60) as resp:
        print("Upload response:", resp.read().decode("utf-8"))


def main() -> int:
    ap = argparse.ArgumentParser(description="Build & upload ToDoHelper .jsonl wordbooks")
    ap.add_argument("--in", dest="src", required=True, help="Input file (.csv/.tsv/.json/.jsonl)")
    ap.add_argument("--out", dest="dst", help="Output .jsonl path")
    ap.add_argument("--title", default="", help="Display title stored in _meta header")
    ap.add_argument("--tag", default=None, help="Optional ECDICT tag filter (e.g. cet4, cet6, ky, ielts)")
    ap.add_argument("--limit", type=int, default=12000, help="Max word count (default 12000)")
    ap.add_argument("--upload", default="", help="Optional device URL to upload directly (e.g. http://192.168.1.50)")
    ap.add_argument("--name", default="", help="Wordbook slug when uploading (e.g. cet6)")
    ap.add_argument("--token", default="", help="Optional X-Auth-Token")
    ap.add_argument("--activate", action="store_true", help="Switch device to this wordbook after upload")
    args = ap.parse_args()

    src = Path(args.src)
    if not src.exists():
        print(f"ERROR: input not found: {src}", file=sys.stderr)
        return 1

    dst = Path(args.dst) if args.dst else src.with_suffix(".jsonl")
    title = args.title or dst.stem

    if src.resolve() == dst.resolve() and args.upload:
        out_path = dst
    else:
        seen: set[str] = set()
        rows: list[dict] = []
        for item in iter_source(src, args.tag):
            key = item["spelling"].lower()
            if key in seen:
                continue
            seen.add(key)
            item_with_id = {"id": len(rows) + 1, **item}
            rows.append(item_with_id)
            if len(rows) >= args.limit:
                break

        with dst.open("w", encoding="utf-8", newline="\n") as f:
            meta = {"_meta": True, "title": title, "lang": "en", "version": 2}
            f.write(json.dumps(meta, ensure_ascii=False) + "\n")
            for r in rows:
                f.write(json.dumps(r, ensure_ascii=False) + "\n")

        size_kb = dst.stat().st_size / 1024.0
        print(f"OK: wrote {len(rows)} unique words to {dst} ({size_kb:.1f} KB, title='{title}')")
        out_path = dst

    if args.upload:
        slug = re.sub(r"[^a-zA-Z0-9_-]", "_", args.name or out_path.stem)[:31]
        upload_book(out_path, args.upload, slug, args.token, args.activate)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
