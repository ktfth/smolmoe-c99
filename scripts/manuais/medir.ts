/** Reproducible acceptance check for the native reader. Run from the project root. */
import { mkdirSync, writeFileSync } from "node:fs";

const runs = [];
for (let i = 0; i < 3; ++i) {
  const proc = Bun.spawnSync(["bun", "test", "tests/desktop.test.ts", "--test-name-pattern", "offline library"], {
    env: { ...process.env, SMOLMOE_BENCH_LIBRARY: "1" },
  });
  const log = proc.stdout.toString() + proc.stderr.toString();
  const volumes = /(\d+) books, (\d+) bytes, (\d+) pages, scan ([\d.]+) ms, open p95 ([\d.]+) ms, max ([\d.]+) ms/.exec(log);
  const search = /ECMA-262 search p95 ([\d.]+) ms/.exec(log);
  if (!proc.success || !volumes || !search) throw Error("Verifique a instalação da biblioteca e do avaliador.\n" + log);
  const [documents, bytes, pages, indexMs, openP95Ms, maxMs] = volumes.slice(1).map(Number);
  runs.push({ documents, bytes, pages, indexMs, openP95Ms, maxMs, searchP95Ms: Number(search[1]) });
}

const limits = { minDocuments: 70, indexMs: 100, firstOpenP95Ms: 150, repeatedOpenP95Ms: 50, searchP95Ms: 20 };
const passed = runs.every((r, i) => r.documents >= limits.minDocuments && r.indexMs <= limits.indexMs &&
  r.openP95Ms <= (i === 0 ? limits.firstOpenP95Ms : limits.repeatedOpenP95Ms) &&
  r.searchP95Ms <= limits.searchP95Ms && r.bytes === runs[0].bytes && r.pages === runs[0].pages);
const report = { date: new Date().toISOString(), passed, limits, runs };
mkdirSync("build", { recursive: true });
writeFileSync("build/biblioteca-metricas.json", JSON.stringify(report, null, 2) + "\n");
console.table(runs);
console.log(passed ? "Critérios atendidos." : "Revise as medições em build/biblioteca-metricas.json.");
if (!passed) process.exitCode = 1;
