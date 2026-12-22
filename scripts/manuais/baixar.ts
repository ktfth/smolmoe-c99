#!/usr/bin/env bun
/**
 * Puts tldr-pages at a pinned commit in DIR, for gen.ts:
 *   bun scripts/manuais/baixar.ts DIR COMMIT
 * Clones https://github.com/tldr-pages/tldr when DIR is not a clone yet (shallow, only that commit), and
 * leaves a clone already at COMMIT alone, so `make manuais` works offline once it has run.
 */
import { existsSync } from "node:fs";
import { join } from "node:path";

const REPO = "https://github.com/tldr-pages/tldr.git";

function git(args: string[]): string {
  const p = Bun.spawnSync(["git", ...args], { stderr: "inherit" });
  if (p.exitCode !== 0) throw new Error(`git ${args.join(" ")} falhou (código ${p.exitCode})`);
  return p.stdout.toString().trim();
}

function main(): void {
  const [dir, commit] = process.argv.slice(2);
  if (!dir || !commit || !/^[0-9a-f]{40}$/.test(commit)) throw new Error("uso: bun scripts/manuais/baixar.ts DIR COMMIT (40 hex)");
  if (!existsSync(join(dir, ".git"))) {
    git(["init", "-q", dir]);
    git(["-C", dir, "remote", "add", "origin", REPO]);
  }
  const sujo = git(["-C", dir, "status", "--porcelain", "--untracked-files=no"]);
  if (sujo) throw new Error(`${dir} tem mudanças locais: apague a pasta ou rode git -C ${dir} checkout -- . antes`);
  const atual = Bun.spawnSync(["git", "-C", dir, "rev-parse", "HEAD"]).stdout.toString().trim();
  if (atual === commit) return;
  git(["-C", dir, "fetch", "-q", "--depth", "1", "origin", commit]);
  git(["-C", dir, "checkout", "-q", "--detach", commit]);
  console.error(`tldr-pages em ${dir}, commit ${commit}`);
}

if (import.meta.main) main();
