"""Build the optional offline library. Standard library only, no network at runtime."""
import hashlib
import json
import re
import tarfile
import urllib.request
from collections import defaultdict
from html.parser import HTMLParser
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
CACHE = ROOT / "downloads/library"
OUT = ROOT / "manuais/biblioteca"
SOURCES = ROOT / "manuais/fontes"
HERE = Path(__file__).parent
HASHES = json.loads((HERE / "biblioteca-sha256.json").read_text())
REV = "0f42ac73308b35e5d595f1a6d8c593e59be05054"
INDEX = []
EXTRA = {
    3986: "URI e sintaxe", 5234: "ABNF", 6265: "Cookies HTTP", 6901: "JSON Pointer",
    6902: "JSON Patch", 7239: "Forwarded", 7301: "ALPN", 7541: "HPACK",
    7838: "Serviços alternativos HTTP", 8288: "Web Linking", 8441: "WebSocket via HTTP/2",
    8941: "Campos estruturados HTTP (histórico)", 9001: "TLS para QUIC",
    9002: "QUIC e controle de congestionamento", 9204: "QPACK", 9218: "Prioridades HTTP",
    9220: "WebSocket via HTTP/3", 9297: "Datagramas HTTP", 9421: "HTTP Message Signatures",
    9651: "Campos estruturados HTTP",
}


def fetch(name, url):
    p = CACHE / name
    if p.exists():
        data = p.read_bytes()
    else:
        with urllib.request.urlopen(url, timeout=90) as response:
            data = response.read()
    if hashlib.sha256(data).hexdigest() != HASHES[name]:
        raise ValueError(f"SHA-256 divergente em {name}")
    if not p.exists():
        p.write_bytes(data)
    return data


def book(key, section, title, url, body):
    data = body.encode("utf-8") if isinstance(body, str) else body
    data.decode("utf-8")
    if not data or b"\0" in data or len(data) > 16 * 1024**2:
        raise ValueError(key)
    header = f"SMDOC1\t{section}\t{title}\t{url}\n".encode()
    target = OUT / (key + ".smdoc")
    tmp = target.with_suffix(".part")
    tmp.write_bytes(header + data)
    tmp.replace(target)
    INDEX.append(target.name.encode() + b"\t" + header)


class Spec(HTMLParser):
    """Keep specification text, grammar, step labels, tables and annexes. Skip site chrome."""
    def __init__(self):
        super().__init__()
        self.depth = self.hide = self.pre = 0
        self.parts = []

    def handle_starttag(self, tag, attrs):
        attrs = dict(attrs)
        if tag == "div" and (self.depth or attrs.get("id") == "spec-container"):
            self.depth += 1
        if not self.depth:
            return
        if tag == "pre":
            self.pre += 1
        if tag in ("script", "style"):
            self.hide += 1
        elif tag in ("h1", "h2", "h3", "h4"):
            self.parts.append("\n\n## ")
        elif tag in ("p", "table", "pre", "emu-grammar", "figure", "emu-note"):
            self.parts.append("\n\n")
        elif tag in ("li", "br", "tr", "dt", "dd", "emu-production", "emu-rhs"):
            self.parts.append("\n")
        elif tag == "img":
            self.parts.append(attrs.get("alt", ""))

    def handle_endtag(self, tag):
        if not self.depth:
            return
        if tag == "pre":
            self.pre -= 1
        if tag == "div":
            self.depth -= 1
        elif tag in ("script", "style"):
            self.hide -= 1
        elif tag in ("th", "td"):
            self.parts.append(" | ")
        elif tag in ("h1", "h2", "h3", "h4", "pre", "p", "table", "ol", "ul", "emu-production"):
            self.parts.append("\n")

    def handle_data(self, data):
        if self.depth and not self.hide:
            self.parts.append(data if self.pre else re.sub(r"[ \t\r\n]+", " ", data))


def ecma():
    for n, edition, title in [(262, 17, "ECMAScript 2026"), (402, 13, "ECMAScript Intl 2026")]:
        url = f"https://{n}.ecma-international.org/{edition}.0/"
        raw = fetch(f"{n}-{edition}.html", url)
        (SOURCES / f"ecma{n}.html").write_bytes(raw)
        parser = Spec()
        parser.feed(raw.decode())
        parser.close()
        body = re.sub(r"\n[ \t]*(?:\n[ \t]*)+\n", "\n\n", "".join(parser.parts)).strip()
        body = re.sub(r"\n[ \t]+\n", "\n\n", body)
        if parser.depth or "Copyright" not in body or len(body) < 100000:
            raise ValueError(f"ECMA-{n} incompleta")
        book(f"ecma{n}", "ECMA", f"ECMA-{n} · {title}", url, body)


def typescript():
    fetch("ts.tar.gz", f"https://codeload.github.com/microsoft/TypeScript-Website/tar.gz/{REV}")
    groups = defaultdict(list)
    base = f"https://github.com/microsoft/TypeScript-Website/tree/{REV}"
    with tarfile.open(CACHE / "ts.tar.gz") as tar:
        for item in tar:
            if not item.isfile():
                continue
            path = item.name.split("/", 1)[-1]
            if path in ("LICENSE", "LICENSE-CODE"):
                (SOURCES / ("TypeScript-" + path)).write_bytes(tar.extractfile(item).read())
                continue
            found = re.fullmatch(r"packages/(documentation|tsconfig-reference|glossary|playground-handbook)/copy/en/(.+)\.mdx?", path)
            if not found:
                continue
            package, part = found.groups()
            group = package if package != "documentation" else (part.partition("/")[0] if "/" in part else "extras")
            source = tar.extractfile(item).read().decode("utf-8-sig")
            groups[group].append((part, source))
    labels = {"handbook-v2": "Handbook", "handbook-v1": "Handbook clássico",
              "tsconfig-reference": "TSConfig", "get-started": "Primeiros passos",
              "reference": "Referência", "modules-reference": "Módulos",
              "project-config": "Configuração de projetos", "declaration-files": "Declarações",
              "release-notes": "Notas de versão", "glossary": "Glossário"}
    for key, pages in sorted(groups.items()):
        label = labels.get(key, key.replace("-", " ").title())
        parts = []
        for name, raw in sorted(pages):
            # Keep all source Markdown in the archive. Omit site routing metadata from the reader.
            text = re.sub(r"\A---\r?\n.*?\r?\n---\r?\n", "", raw, count=1, flags=re.S)
            parts.append(f"# {name.split('/')[-1]}\n\n{text.strip()}\n")
        book("ts-" + key, "TypeScript", "TypeScript · " + label, base + "/packages",
             "\n".join(parts) + "\n\nMicrosoft · TypeScript-Website · " + REV + "\nLicença em fontes/TypeScript-LICENSE\n")
    print("TypeScript:", sum(map(len, groups.values())), "arquivos Markdown em", len(groups), "volumes")


def rfcs():
    names = {int(i): n for i, n in re.findall(r"^### RFC (\d+) — (.+)$", (ROOT / "docs/RFCS.md").read_text(encoding="utf8"), re.M)}
    names.update(EXTRA)
    pinned = json.loads((HERE / "rfc-sha256.json").read_text())
    for n, title in names.items():
        name = f"rfc{n}.txt"
        url = "https://www.rfc-editor.org/rfc/" + name
        if n in EXTRA:
            data = fetch(name, url)
        else:
            data = (ROOT / "manuais/rfc" / name).read_bytes()
            if hashlib.sha256(data).hexdigest() != pinned[str(n)]:
                raise ValueError(name)
        book(f"rfc{n}", "RFC", f"RFC {n} · {title}", url, data)
    print("RFCs:", len(names))


if __name__ == "__main__":
    for directory in (CACHE, OUT, SOURCES):
        directory.mkdir(parents=True, exist_ok=True)
    rfcs()
    typescript()
    ecma()
    index = OUT / "index.tsv"
    tmp = index.with_suffix(".part")
    tmp.write_bytes(b"".join(sorted(INDEX)))
    tmp.replace(index)
    print("Biblioteca:", len(INDEX), "documentos")
