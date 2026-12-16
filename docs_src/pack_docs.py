#!/usr/bin/env python3
"""Pack PicoDeck docs into a self-extracting PDOC archive for the Docs app.

Outputs (into --out, default build/docs-assets):
  docs.pak       full archive (INDEX.TXT + Pxx.TXT pages)
  docs.pak.NNN   3 KB chunks for the PicoPad 4 KB HTTP buffer
  index.txt      storefront manifest (docs|version|size|url|name)

Usage: python3 docs_src/pack_docs.py [--out DIR]
"""
import argparse
import re
import struct
from pathlib import Path

HERE = Path(__file__).resolve().parent
WRAP = 50

DEVELOPER_CODES = [
    "Developer codes",
    "",
    "Enter in Calculator (with brackets):",
    "(35)789789  Credential manager toggle",
    "(35)471471  Hotspot settings",
    "(35)108108  Log mode",
    "(35)888222  Settings editor",
    "(35)888999  Companion console",
]


def strip_md(line):
    line = re.sub(r'!\[([^]]*)\]\([^)]*\)', r'\1', line)
    line = re.sub(r'\[([^]]+)\]\(([^)]+)\)', r'\1 (\2)', line)
    line = line.replace('`', '')
    line = line.replace('**', '').replace('__', '')
    return line.rstrip()


def wrap_line(text, width=WRAP, prefix='', cont=''):
    words = text.split()
    if not words:
        return ['']
    out = []
    cur = prefix
    for w in words:
        if len(w) > width - len(cont):
            w = w[:max(1, width - len(cont))]
        if cur.strip() and len(cur) + 1 + len(w) > width:
            out.append(cur.rstrip())
            cur = cont + w
        else:
            cur = (cur + ' ' + w) if cur.strip() else (cur + w)
    out.append(cur.rstrip())
    return out


def convert_markdown(text):
    lines = []
    in_code = False
    for raw in text.splitlines():
        line = raw.rstrip()
        if line.strip().startswith('```'):
            in_code = not in_code
            lines.append('')
            continue
        if in_code:
            lines.extend(wrap_line(line if line.strip() else '', WRAP, '  ', '  '))
            continue
        s = line.strip()
        if not s:
            lines.append('')
            continue
        if s.startswith('<!--') or s.startswith('-->'):
            continue
        if s.startswith('#'):
            t = s.lstrip('#').strip()
            if t:
                lines.append('')
                lines.extend(wrap_line(t.upper(), WRAP))
                lines.append('')
            continue
        if s.startswith('|'):
            if re.fullmatch(r'[\s|:-]+', s):
                continue
            cells = [strip_md(c.strip()) for c in s.strip('|').split('|')]
            s = '  '.join(c for c in cells if c)
        s = strip_md(s)
        if not s:
            continue
        m = re.match(r'^(\s*[-*+]\s+|\s*\d+\.\s+)(.*)$', s)
        if m:
            pref = '  ' if m.group(1).startswith(' ') or m.group(1)[0].isdigit() else '- '
            lines.extend(wrap_line(m.group(2), WRAP, pref, pref))
        elif s.startswith('>'):
            lines.extend(wrap_line(s.lstrip('> ').strip(), WRAP - 2, '> ', '> '))
        elif s.startswith('```'):
            continue
        else:
            lines.extend(wrap_line(s, WRAP))
    # collapse >2 blank lines
    out = []
    blank = 0
    for l in lines:
        if l.strip() == '':
            blank += 1
            if blank <= 2:
                out.append('')
        else:
            blank = 0
            out.append(l)
    return out


def split_sections(path, doc_title):
    text = path.read_text(encoding='utf-8')
    sections = []
    title = doc_title
    buf = []
    in_code = False
    for raw in text.splitlines():
        if raw.strip().startswith('```'):
            in_code = not in_code
        if not in_code and raw.startswith('## '):
            if any(x.strip() for x in buf):
                sections.append((title, buf))
            title = raw[3:].strip()
            buf = []
        elif not in_code and raw.startswith('# '):
            continue
        else:
            buf.append(raw)
    if any(x.strip() for x in buf):
        sections.append((title, buf))
    if not sections:
        sections = [(doc_title, text.splitlines())]
    return sections


def make_pages():
    pages = []
    for fname, title in [
        ('using-picodeck.md', 'Using PicoDeck'),
        ('making-apps.md', 'Making Apps'),
        ('contributing.md', 'Contributing'),
    ]:
        path = HERE / fname
        for sec_title, raw_lines in split_sections(path, title):
            body = convert_markdown('\n'.join(raw_lines))
            # keep pages within the app's 8 KB page buffer
            chunk_title = sec_title
            chunk = []
            size = 0
            part = 1
            for line in body:
                if size + len(line) + 1 > 6500 and any(x.strip() for x in chunk):
                    pages.append((chunk_title, chunk))
                    part += 1
                    chunk_title = f"{sec_title} ({part})"[:44]
                    chunk = []
                    size = 0
                chunk.append(line)
                size += len(line) + 1
            if any(x.strip() for x in chunk):
                pages.append((chunk_title, chunk))
    pages.append(('Developer codes', DEVELOPER_CODES))
    return pages


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--out', type=Path, default=Path('build/docs-assets'))
    args = ap.parse_args()
    out = args.out
    out.mkdir(parents=True, exist_ok=True)

    pages = make_pages()
    entries = []
    index_lines = []
    for n, (title, lines) in enumerate(pages):
        name = f'P{n:02d}.TXT'
        data = ('\n'.join(lines).strip('\n') + '\n').encode('utf-8', 'replace')
        entries.append((name, data))
        safe_title = title.replace('|', '-')[:44]
        index_lines.append(f'{safe_title}|{name}')
    index_data = ('\n'.join(index_lines) + '\n').encode('utf-8')
    entries.insert(0, ('INDEX.TXT', index_data))

    count = len(entries)
    header = bytearray(b'PDOC' + struct.pack('<HH', 1, count))
    for name, data in entries:
        if len(name) > 11:
            raise SystemExit(f'name too long: {name}')
        header += name.encode('ascii').ljust(12, b'\0')
        header += struct.pack('<I', len(data))
    pack = bytes(header) + b''.join(data for _, data in entries)
    (out / 'docs.pak').write_bytes(pack)

    chunk = 3072
    nchunks = (len(pack) + chunk - 1) // chunk
    for n in range(nchunks):
        (out / f'docs.pak.{n:03d}').write_bytes(pack[n * chunk:(n + 1) * chunk])

    version = '1.0'
    manifest = f'docs|{version}|{len(pack)}|docs.pak|PicoDeck Docs\n'
    (out / 'index.txt').write_text(manifest, encoding='utf-8')
    print(f'packed {len(pages)} pages -> {out / "docs.pak"} ({len(pack)} B, {nchunks} chunks)')


if __name__ == '__main__':
    main()
