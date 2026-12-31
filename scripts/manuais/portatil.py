"""Assemble the Windows Q5 reader with generated volumes, excluding personal imports."""
import argparse
from pathlib import Path
from zipfile import ZipFile, ZIP_DEFLATED, ZIP_STORED

root = Path(__file__).resolve().parents[2]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--gui", type=Path, default=root / "dist/kimi-k3-0.40b-q5-gui.exe",
                    help="Q5 executable to bundle if the installed copy is in use")
gui = parser.parse_args().gui
library = root / "manuais/biblioteca"
output = root / "dist/Kimi-Manuais-Q5.zip"
temp = output.with_suffix(".part")

files = ["LICENSE", "THIRD_PARTY.md", "docs/MANUAIS.md", "docs/RFCS.md",
         "third_party/imgui/LICENSE.txt", "manuais/todos.smman", "manuais/biblioteca/index.tsv",
         "manuais/fontes/TypeScript-LICENSE", "manuais/fontes/TypeScript-LICENSE-CODE",
         "manuais/fontes/ecma262.html", "manuais/fontes/ecma402.html",
         "models/kimi-k3-0.40b/provenance.json"]
files.extend(p.relative_to(root).as_posix() for p in (root / "licenses").glob("*.txt"))
for row in (library / "index.tsv").read_text(encoding="utf8").splitlines():
    name = row.split("\t", 1)[0]
    if not name.endswith(".smdoc") or Path(name).name != name or ":" in name:
        raise ValueError(name)
    files.append("manuais/biblioteca/" + name)

with ZipFile(temp, "w", ZIP_DEFLATED, compresslevel=4) as archive:
    archive.write(gui, "kimi-k3-0.40b-q5-gui.exe", ZIP_STORED)
    archive.write(root / "docs/BIBLIOTECA.md", "LEIA-ME.md")
    archive.write(root / "downloads/kimi-k3-0.40b/README.md", "modelo/README.md")
    for file in files:
        archive.write(root / file, file)
with ZipFile(temp) as archive:
    bad = archive.testzip()
    if bad:
        raise ValueError(bad)
temp.replace(output)
print(output, output.stat().st_size, "bytes")
