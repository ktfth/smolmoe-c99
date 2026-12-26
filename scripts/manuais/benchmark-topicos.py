#!/usr/bin/env python3
"""Benchmark offline de manuais. Requer só Python, o binário e o catálogo já gerado."""
import argparse
import collections
import hashlib
import json
import math
import os
from pathlib import Path
import random
import re
import subprocess
import time

ROOT = Path(__file__).resolve().parents[2]
DATA = ROOT / "tests/evals/topicos"
HEADER = re.compile(rb"^Exemplos do manual de (.*?) \((.*?)\)(?:: |\r?\n)")
LOCALE = {"common": ("", "sh", "bash"), "linux": ("No Linux, ", "sh", "bash"),
          "windows": ("No PowerShell, ", "pwsh", "powershell"), "osx": ("No macOS, ", "sh", "bash"),
          "postgres": ("No PostgreSQL, ", "sh", "sql"), "sqlserver": ("No SQL Server, ", "sh", "sql")}
TEMPLATES = ("qual é a referência de {nome}?", "consulte a documentação de {nome}.",
             "mostre a página do manual de {nome}.", "quais exemplos o manual de {nome} oferece?",
             "traga o trecho do catálogo dedicado a {nome}.", "quero a página de referência para {nome}.")

def sha(data):
    return hashlib.sha256(data).hexdigest()

def files(name):
    return (DATA / name).read_text(encoding="utf-8").splitlines()

def example_cases(filename):
    items = []
    for line in files(filename):
        topic, shell, page, expression, prompt = line.split("\t")
        items.append(dict(group="exemplo", topic=topic, shell=shell, pages=[page], regex=expression, prompt=prompt))
    return items

def task_cases(filename):
    items = []
    for line in files(filename):
        topic, shell, pages, *prompts = line.split("\t")
        for prompt in prompts:
            source = {"sql-postgres": "documentação do PostgreSQL", "sql-server": "Microsoft Learn"}.get(topic)
            items.append(dict(group="tarefa", topic=topic, shell=shell, pages=pages.split("|"), prompt=prompt,
                              **({"source": source, "fence": "sql"} if source else {})))
    return items

def cases():
    items = []
    for i, line in enumerate(files("nomes.tsv")):
        platform, name, source = line.split("\t")
        pre, shell, fence = LOCALE[platform]
        items.append(dict(group="nome", topic=platform, shell=shell, pages=[name], source=source, fence=fence,
                          prompt=(pre + TEMPLATES[i % len(TEMPLATES)].format(nome=name)).strip()))
    items.extend(task_cases("tarefas.tsv"))
    items.extend(example_cases("exemplos.tsv"))
    items.extend(dict(group="recusa", topic="fora-do-catalogo", shell="sh", pages=[], prompt=line)
                 for line in files("recusas.txt"))
    assert len(items) == len({" ".join(x["prompt"].casefold().split()) for x in items}) >= 2000
    for i, item in enumerate(items, 1):
        item["id"] = i
    random.Random(488116).shuffle(items)
    return items

def resolve(exe):
    return Path(exe).resolve()

def measure(executable, mode, catalog, item):
    argv = [executable, "--buscar-manual", "--manuais", catalog, "--shell", item["shell"], "--prompt", item["prompt"]]
    if mode == "rapido":
        argv.extend(["--modo-manuais", "rapido"])
    start = time.perf_counter_ns()
    try:
        r = subprocess.run(argv, stdin=subprocess.DEVNULL, capture_output=True, timeout=10,
                           env={**os.environ, "SMOLMOE_MANUAIS": ""})
    except (OSError, subprocess.TimeoutExpired) as e:
        return {"erro": type(e).__name__, "ms": (time.perf_counter_ns()-start)/1e6, "ok": False}
    elapsed = (time.perf_counter_ns()-start)/1e6
    m = HEADER.match(r.stdout)
    page, source = (x.decode("utf-8", "replace") for x in m.groups()) if m else (None, None)
    lines = r.stdout.decode("utf-8", "replace").splitlines()
    fence = lines[1][3:] if len(lines) > 1 and lines[1].startswith("```") else None
    count = (len(lines)-3)//2
    commands = lines[3:-1:2]
    valid_hit = (r.returncode == 0 and m is not None and not r.stderr and fence is not None and
                 1 <= count <= (1 if mode == "rapido" else 3) and len(lines) == 3+count*2 and
                 lines[-1] == "```" and all(lines[i].startswith("# ") and lines[i+1] for i in range(2,len(lines)-1,2)))
    miss = r.returncode == 2 and not r.stdout and b"nenhum trecho" in r.stderr
    ok = miss if not item["pages"] else (
        valid_hit and page in item["pages"] and ("source" not in item or source == item["source"]) and
        ("fence" not in item or fence == item["fence"]) and
        ("regex" not in item or any(re.search(item["regex"], c, re.I) for c in commands)))
    return dict(rc=r.returncode, page=page, source=source, fence=fence, ms=round(elapsed,4),
                erro=None if valid_hit or miss else "saida_invalida",
                ok=bool(ok), sha256=sha(r.stdout))

def percentile(values, q):
    return round(sorted(values)[math.ceil(len(values)*q)-1], 3)

def summary(rows):
    result = {}
    for group in sorted({r["grupo"] for r in rows}):
        rs = [r for r in rows if r["grupo"] == group]
        result[group] = dict(n=len(rs), certas=sum(r["ok"] for r in rs), erros=sum(bool(r["erro"]) for r in rs),
                             absteve=sum(r.get("rc")==2 for r in rs))
    if rows[0]["modo"] == "rapido":
        for group in result:
            values = [r["ms"] for r in rows if r["grupo"]==group]
            result[group]["ms"] = {f"p{int(p*100)}": percentile(values,p) for p in (.5,.95,.99,1)}
    return result

def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--binario", required=True)
    ap.add_argument("--catalogo", default="manuais/todos.smman")
    ap.add_argument("--saida", required=True, type=Path)
    ap.add_argument("--validacao-tarefas", action="store_true", help="roda só a validação separada de tarefas")
    ap.add_argument("--validacao-exemplos", action="store_true", help="roda só os exemplos da validação separada")
    ap.add_argument("--modo", choices=["preciso","rapido"], default="preciso")
    ap.add_argument("--baseline-rapido", help="opcional: mede o rápido em pares de ordem alternada")
    opts=ap.parse_args()
    opts.saida.mkdir(parents=True,exist_ok=True)
    catalog=resolve(opts.catalogo)
    exe=resolve(opts.binario)
    if opts.validacao_exemplos and opts.validacao_tarefas:
        ap.error("escolha um conjunto de validação por rodada")
    if opts.validacao_exemplos or opts.validacao_tarefas:
        corpus = (example_cases("validacao-exemplos.tsv") if opts.validacao_exemplos
                  else task_cases("validacao-tarefas.tsv"))
        for i,item in enumerate(corpus,1):
            item["id"]=i
    else:
        corpus=cases()
    manifest="".join(json.dumps(x,ensure_ascii=False)+"\n" for x in corpus).encode()
    target=opts.saida/"manifesto.jsonl"
    if target.exists() and target.read_bytes()!=manifest:
        ap.error("a pasta já contém outro manifesto")
    target.write_bytes(manifest)
    if opts.baseline_rapido and opts.modo!="rapido":
        ap.error("--baseline-rapido requer --modo rapido")
    targets = [(opts.modo,exe)]
    if opts.baseline_rapido:
        targets.append(("base-rapido",resolve(opts.baseline_rapido)))
    for _, binary in targets:
        for case in corpus[:8]:
            measure(binary,opts.modo,catalog,case)
    rows=collections.defaultdict(list)
    with (opts.saida/"resultados.jsonl").open("w",encoding="utf-8") as f:
        for i,item in enumerate(corpus):
            for name,binary in targets[::(-1 if i%2 else 1)]:
                r=measure(binary,opts.modo,catalog,item)
                row=dict(id=item["id"], grupo=item["group"], topico=item["topic"], modo=opts.modo, braço=name, **r)
                rows[name].append(row)
                f.write(json.dumps(row,ensure_ascii=False)+"\n")
            if (i+1)%100==0:
                f.flush()
                print(i+1,flush=True)
    report=dict(casos=len(corpus), manifesto_sha256=sha(manifest), catalogo_sha256=sha(catalog.read_bytes()),
                resultados={name:summary(rs) for name,rs in rows.items()})
    (opts.saida/"resumo.json").write_text(json.dumps(report,ensure_ascii=False,indent=2)+"\n")
    print(json.dumps(report,ensure_ascii=False))
    return int(any(r["erro"] for rs in rows.values() for r in rs))
if __name__=="__main__":
    raise SystemExit(main())
