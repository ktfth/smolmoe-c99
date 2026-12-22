/**
 * Where the manuals of manuais/todos.smman come from, each at a pinned commit.
 * Licenses and notices are in THIRD_PARTY.md. baixarFonte() fetches only the listed folders, so sql-docs (gigabytes)
 * costs a few megabytes; a folder already at its commit is left alone, so a second run is offline.
 */
import { existsSync } from "node:fs";
import { join } from "node:path";

export interface Fonte {
  readonly pasta: string;
  readonly repo: string;
  readonly commit: string;
  readonly caminhos: readonly string[];
}

export const FONTES = {
  windows: { pasta: "windowsserverdocs", repo: "https://github.com/MicrosoftDocs/windowsserverdocs",
    commit: "db40d428522dcc1565f485823e927190b391ca67", caminhos: ["/WindowsServerDocs/administration/windows-commands/*.md"] },
  powershell: { pasta: "powershell-docs", repo: "https://github.com/MicrosoftDocs/PowerShell-Docs",
    commit: "7fc681d1cd5cfb1a3129621e5be5d53fcee80f66",
    caminhos: ["/reference/7.5/Microsoft.PowerShell.*/*.md", "/reference/7.5/CimCmdlets/*.md"] },
  sqlserver: { pasta: "sql-docs", repo: "https://github.com/MicrosoftDocs/sql-docs",
    commit: "3627e12df9ef0a40ac2ece315781129eebcd32da",
    caminhos: ["/docs/t-sql/**/*.md", "/docs/includes/ss*.md", "/docs/relational-databases/system-dynamic-management-objects/*.md",
      "/docs/relational-databases/system-stored-procedures/*.md"] },
  postgres: { pasta: "postgres", repo: "https://github.com/postgres/postgres",
    commit: "4aa1e5c0253bac094fc11b2c3216ca4ef4df3379", caminhos: ["/doc/src/sgml/ref/*.sgml"] },
  cheat: { pasta: "cheatsheets", repo: "https://github.com/cheat/cheatsheets",
    commit: "36bdb99dcfadde210503d8c2dcf94b34ee950e1d", caminhos: ["/*"] },
} as const satisfies Record<string, Fonte>;

async function git(args: readonly string[]): Promise<string> {
  const p = Bun.spawn(["git", ...args], { stdout: "pipe", stderr: "inherit" });
  const saida = await new Response(p.stdout).text();
  if ((await p.exited) !== 0) throw new Error(`git ${args.join(" ")} falhou`);
  return saida.trim();
}

export async function baixarFonte(f: Fonte, raiz: string): Promise<void> {
  const dir = join(raiz, f.pasta);
  if (!existsSync(join(dir, ".git"))) {
    await git(["init", "-q", dir]);
    await git(["-C", dir, "remote", "add", "origin", f.repo]);
    await git(["-C", dir, "config", "core.longpaths", "true"]);
  }
  const sujo = await git(["-C", dir, "status", "--porcelain", "--untracked-files=no"]);
  if (sujo) throw new Error(`${dir} tem mudanças locais: desfaça-as ou apague a pasta antes`);
  await git(["-C", dir, "sparse-checkout", "set", "--no-cone", ...f.caminhos]);
  const atual = Bun.spawnSync(["git", "-C", dir, "rev-parse", "-q", "--verify", "HEAD"]).stdout.toString().trim();
  if (atual === f.commit) return;
  await git(["-C", dir, "fetch", "-q", "--depth", "1", "--filter=blob:none", "origin", f.commit]);
  await git(["-C", dir, "checkout", "-q", "--detach", f.commit]);
  console.error(`${f.pasta}: commit ${f.commit}`);
}

/** All of them at once. One that fails does not end the program while another's git is still writing: that would leave
 * a lock and a half-made folder behind. */
export async function baixarTodas(raiz: string): Promise<void> {
  const rs = await Promise.allSettled(Object.values(FONTES).map((f) => baixarFonte(f, raiz)));
  const erros = rs.flatMap((r) => (r.status === "rejected" ? [String((r.reason as Error).message)] : []));
  if (erros.length) throw new Error(erros.join("\n"));
}
