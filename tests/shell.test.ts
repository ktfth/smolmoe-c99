/**
 * "!comando" in the chat: with --shell-escape, a line typed on its own runs in
 * the user's shell. Without it (the default) nothing typed runs, in a terminal
 * or on piped input, while recipes and the command check still show what to
 * read. A pasted line never runs, and nothing the model writes is ever a
 * command. The last of --shell-escape and --no-shell-escape wins. Only benign
 * commands that write a marker file run here. Runs the real chat, so it needs
 * the Qwen weights (skipped without them).
 */
import { afterAll, describe, expect, test } from "bun:test";
import { closeSync, existsSync, mkdirSync, openSync, readFileSync } from "node:fs";
import { basename, join } from "node:path";

import { BINARY, CONSOLE_INPUT_BINARY, bundledModel, modelArgs, runWithInput, tempDir, withEnv } from "./support/run";

const qwen = bundledModel("qwen2.5-0.5b-instruct", "tokenizer.qbp");
const work = tempDir("shell");
afterAll(() => work.dispose());

const WINDOWS = process.platform === "win32";
const SLOW = Number(process.env.SMOLMOE_SLOW_MS ?? 180_000);
/* A development machine: "!" runs without asking. Production and the conservative mode ask before a command
 * that does not only read; those tests are at the end. */
const DEV = { SMOLMOE_ENV: "dev" } as const;
type Env = Readonly<Record<string, string | undefined>>;

/* The chat at its fastest: no tools, a small context, short replies. */
const chatArgs = (extra: readonly (string | number)[] = []): string[] =>
  [...modelArgs(qwen!), "--no-tools", "--context", "256", "--tokens", "8", ...extra.map(String)];

function folder(name: string): string {
  const dir = join(work.path, name);
  mkdirSync(dir, { recursive: true });
  return dir;
}

/* The shells this machine has, as --shell values. On Windows, a bash from Git or
 * MSYS2 when there is one (not WSL's, in System32). */
function shells(): string[] {
  if (!WINDOWS) return ["sh"];
  const bash = [join(process.env.ProgramFiles ?? "C:\\Program Files", "Git", "usr", "bin", "bash.exe"),
    Bun.which("bash") ?? ""].find((p) => p && existsSync(p) && !/system32/i.test(p));
  return ["cmd", "powershell", ...(bash ? [bash] : [])];
}

/* A command that prints its arguments one per line, in each shell's syntax, and
 * what it must print. */
function echoArgs(shell: string): { command: string; expected: string } {
  const name = basename(shell).replace(/\.exe$/i, "").toLowerCase();
  if (name === "cmd") return { command: "echo a  b c", expected: "a  b c" };
  if (name === "powershell") return { command: "Write-Output \"a  b\" 'it''s' C:\\dir\\", expected: "a  b\nit's\nC:\\dir\\" };
  return { command: "printf '%s\\n' \"a  b\" 'c \"d\"' \"x\\\\y\"", expected: "a  b\nc \"d\"\nx\\y" };
}

describe.skipIf(!qwen)("!comando with piped input and --shell-escape", () => {
  for (const shell of shells()) {
    const name = basename(shell).replace(/\.exe$/i, "");

    test(`${name}: output, exit code, accented file names and cd`, () => {
      const dir = folder(`run-${name}`);
      mkdirSync(join(dir, "sub pasta"));
      const input = ["!echo smolmoe-ok", "!exit 3", "!echo x > \"arquivo-ç.txt\"", "!cd \"sub pasta\"",
        "!echo y > dentro.txt", "/sair", ""].join("\n");
      const r = runWithInput(chatArgs(["--shell-escape", "--shell", shell]), input, BINARY, dir, DEV);
      expect(r.code).toBe(0);
      expect(r.stderr).toContain("Comandos: !comando roda no");
      expect(r.stdout.toString()).toContain("smolmoe-ok");
      expect(r.stderr).toContain("(código de saída 3)");
      expect(r.stderr).toContain("(pasta atual: ");
      expect(existsSync(join(dir, "arquivo-ç.txt"))).toBe(true);
      expect(existsSync(join(dir, "sub pasta", "dentro.txt"))).toBe(true);
    }, SLOW);

    test(`${name}: quotes, double spaces and backslashes arrive as typed`, () => {
      const { command, expected } = echoArgs(shell);
      const r = runWithInput(chatArgs(["--shell-escape", "--shell", shell]), `!${command}\n/sair\n`, BINARY,
        folder(`quotes-${name}`), DEV);
      expect(r.code).toBe(0);
      expect(r.stdout.toString().replace(/\r\n/g, "\n")).toContain(expected);
    }, SLOW);
  }

  /* A disk question gets the checked command, not the model's (src/recipes.c), and
   * "/rodar" runs it. On Windows this runs the real PowerShell recipe. */
  test("a recipe answers the disk question and /rodar runs it", () => {
    const shell = WINDOWS ? "powershell" : "sh";
    const r = runWithInput(chatArgs(["--shell-escape", "--shell", shell]),
      "/rodar\nverifique o espaço livre do disco\n/rodar\n/sair\n", BINARY, folder(`recipe-${shell}`));
    const out = r.stdout.toString();
    expect(r.code).toBe(0);
    expect(r.stderr).toContain("(nenhum comando sugerido ainda)");
    expect(out).toContain("Comando para ver o espaço em disco");
    expect(out).toContain(WINDOWS ? "Get-PSDrive -PSProvider FileSystem" : "df -h");
    expect(r.stderr).toContain(WINDOWS ? "(rodando: Get-PSDrive" : "(rodando: df -h)");
    if (WINDOWS) expect(out).toContain("Livre(GB)");
    expect(r.stderr).toContain("(código de saída 0)");
  }, SLOW);

  test("/rodar expires at the next question: it never runs the answer to an older one", () => {
    const r = runWithInput(chatArgs(["--shell-escape", "--shell", WINDOWS ? "powershell" : "sh"]),
      "verifique o espaço livre do disco\nqual a capital da França?\n/rodar\n/sair\n", BINARY, folder("recipe-expira"),
      DEV);
    expect(r.code).toBe(0);
    expect(r.stdout.toString()).toContain("Comando para ver o espaço em disco");
    expect(r.stderr).toContain("(nenhum comando sugerido ainda)");
    expect(r.stderr).not.toContain("(rodando:");
  }, SLOW);

  test("piped input runs nothing without --shell-escape: the line is a message", () => {
    const dir = folder("pipe");
    const r = runWithInput(chatArgs(["--shell", WINDOWS ? "cmd" : "sh"]), "!echo x > pwned.txt\n/sair\n", BINARY, dir);
    expect(r.code).toBe(0);
    expect(existsSync(join(dir, "pwned.txt"))).toBe(false);
    expect(r.stderr).not.toContain("Comandos:");
  }, SLOW);

  test("--no-shell-escape keeps \"!\" as text even with --shell-escape before it", () => {
    const dir = folder("off");
    const r = runWithInput(chatArgs(["--shell-escape", "--no-shell-escape"]), "!echo x > off.txt\n/rodar\n/sair\n", BINARY,
      dir);
    expect(r.code).toBe(0);
    expect(existsSync(join(dir, "off.txt"))).toBe(false);
    expect(r.stderr).not.toContain("(rodando:");
  }, SLOW);

  test("the last flag wins: --shell-escape after --no-shell-escape runs a typed line", () => {
    const dir = folder("last-wins");
    const r = runWithInput(chatArgs(["--no-shell-escape", "--shell-escape", "--shell", WINDOWS ? "cmd" : "sh"]),
      "!echo x > marcador-ultima.txt\n/sair\n", BINARY, dir, DEV);
    expect(r.code).toBe(0);
    expect(existsSync(join(dir, "marcador-ultima.txt"))).toBe(true);
  }, SLOW);

  test("a command cut at the line limit is refused, not run in part", () => {
    const dir = folder("cut");
    /* The line cap is 4 bytes per token of --context: 1024 at 256. (At --context 64 the system prompt no longer
     * fits, so the chat would not start.) A dev machine, so nothing but the cut can refuse it. */
    const long = `!echo x > cortado.txt ${"a".repeat(1200)}`;
    const r = runWithInput(chatArgs(["--shell-escape"]), `${long}\n/sair\n`, BINARY, dir, DEV);
    expect(r.code).toBe(0);
    expect(r.stderr).toContain("(comando longo demais: não executado)");
    expect(existsSync(join(dir, "cortado.txt"))).toBe(false);
  }, SLOW);

  test("a bare \"!\" explains itself, and an unknown --shell is an error", () => {
    const r = runWithInput(chatArgs(["--shell-escape"]), "!\n/sair\n", BINARY, folder("bare"));
    expect(r.stderr).toContain("(escreva o comando depois do !");
    const bad = runWithInput(chatArgs(["--shell", "notepad"]), "/sair\n");
    expect(bad.code).toBe(1);
    expect(bad.stderr).toContain("--shell: shell desconhecido: 'notepad'");
  }, SLOW);
});

/* A line already waiting when the chat starts reading looks like a paste, so
 * these tests type only once the chat is ready: its prompt ("[conservador] > ",
 * "[dev] > "...) shows. The banner is not enough: notices follow it. */
const READY = "] > ";

/* Pastes and typing in a real console, through tests/support/console_input.c:
 * one step arrives at once (a paste), "+N" waits N ms (a person between lines),
 * "?TEXT" waits for TEXT on the screen. */
describe.skipIf(!qwen || !WINDOWS)("!comando in a Windows console", () => {
  const session = (steps: readonly string[], dir: string, env: Env = DEV) =>
    Bun.spawnSync([CONSOLE_INPUT_BINARY, `?${READY}`, ...steps, "--", BINARY, ...chatArgs(["--shell-escape", "--shell", "cmd"])],
      { cwd: dir, stdout: "pipe", stderr: "pipe", env: withEnv(env) });

  test("a line typed on its own runs", () => {
    const dir = folder("console-typed");
    expect(session(["!echo x > digitado.txt\n", "+1500", "/sair\n"], dir).exitCode).toBe(0);
    expect(existsSync(join(dir, "digitado.txt"))).toBe(true);
  }, SLOW);

  test("a pasted block never runs, not even with the \"!\" line first", () => {
    const dir = folder("console-pasted");
    expect(session(["!echo x > colado.txt\nsegunda linha\n", "+4000", "/sair\n"], dir).exitCode).toBe(0);
    expect(existsSync(join(dir, "colado.txt"))).toBe(false);
  }, SLOW);

  test("a \"!\" line hidden inside pasted text does not run", () => {
    const dir = folder("console-hidden");
    expect(session(["texto copiado de um site\n!echo x > escondido.txt\nmais texto\n", "+4000", "/sair\n"], dir)
      .exitCode).toBe(0);
    expect(existsSync(join(dir, "escondido.txt"))).toBe(false);
  }, SLOW);

  test("a paste that arrives in two pieces does not run its second piece", () => {
    /* 300 ms is past the 100 ms same-read window. The reply may already be done; the second
     * piece is still the same paste because it follows the first line inside the follow window. */
    const dir = folder("console-gap");
    const steps = [`?${READY}`, "texto copiado\n", "+300", "!echo x > lacuna.txt\n",
      /* once the chat has read the second piece: on a slow machine a fixed pause left "/sair" inside that paste */
      "?(texto colado", "+500", "/sair\n"];
    const r = Bun.spawnSync([CONSOLE_INPUT_BINARY, ...steps, "--", BINARY,
      ...chatArgs(["--shell-escape", "--shell", "cmd", "--tokens", "32"])], { cwd: dir, stdout: "pipe", stderr: "pipe", env: withEnv(DEV) });
    expect(r.exitCode).toBe(0);
    expect(existsSync(join(dir, "lacuna.txt"))).toBe(false);
  }, SLOW);
});

/* The same on a Linux terminal: util-linux `script` gives the chat a pty, and
 * what one printf writes arrives at once, as a paste does. Instead of fixed
 * pauses (a sanitizer build answers far slower), the input waits until the
 * transcript shows the chat's Nth prompt ("[conservador] > ", or the machine role in brackets). */
const q = (s: string) => `'${s.replace(/'/g, "'\\''")}'`;
const prompts = (n: number) =>
  `k=0; until [ "$(grep -cE '^\\[[^]]+\\] > ' transcript.txt 2>/dev/null)" -ge ${n} ] || [ $k -ge 1200 ]; do sleep 0.1; k=$((k+1)); done`;
describe.skipIf(!qwen || process.platform !== "linux" || !Bun.which("script"))("!comando in a Linux terminal", () => {
  const session = (input: string, dir: string, env: Env = DEV) => {
    const chat = [BINARY, ...chatArgs(["--shell-escape", "--shell", "sh", "--tokens", "32"])].map(q).join(" ");
    return Bun.spawnSync(["sh", "-c", `(${input}) | script -qec ${q(chat)} /dev/null > transcript.txt 2>&1`],
      { cwd: dir, stdout: "pipe", stderr: "pipe", env: withEnv(env) });
  };

  test("a line typed on its own runs", () => {
    const dir = folder("pty-typed");
    expect(session(`${prompts(1)}; printf '!echo x > digitado.txt\\n'; ${prompts(2)}; printf '/sair\\n'`, dir)
      .exitCode).toBe(0);
    expect(existsSync(join(dir, "digitado.txt"))).toBe(true);
  }, SLOW);

  test("a pasted block never runs", () => {
    const dir = folder("pty-pasted");
    expect(session(`${prompts(1)}; printf 'texto\\n!echo x > colado.txt\\n'; ${prompts(2)}; printf '/sair\\n'`, dir)
      .exitCode).toBe(0);
    expect(existsSync(join(dir, "colado.txt"))).toBe(false);
  }, SLOW);

  test("a single pasted line with Enter does not run (bracketed paste), and typing after it does", () => {
    /* What a terminal sends for a paste once the chat asked for bracketed paste: the end marker comes
     * after the newline, so it starts the next line, which the user then types. */
    const dir = folder("pty-bracketed");
    const input = `${prompts(1)}; printf '\\033[200~!echo x > colado.txt\\n\\033[201~'; ${prompts(2)}; ` +
      `printf '!echo x > depois.txt\\n'; ${prompts(3)}; printf '/sair\\n'`;
    expect(session(input, dir).exitCode).toBe(0);
    expect(existsSync(join(dir, "colado.txt"))).toBe(false);
    expect(existsSync(join(dir, "depois.txt"))).toBe(true);
  }, SLOW);

  test("a single log line pasted with bracketed paste forces no tool", () => {
    /* Typed, the time zone of an ISO timestamp (+03:00) reads as a sum and the runtime would force calcular when
     * the model does not call it; pasted, it is a log line. The model may still call a tool itself. */
    const dir = folder("pty-log-line");
    const chat = [BINARY, ...modelArgs(qwen!), "--context", "512", "--tokens", "16"].map(q).join(" ");
    const line = "2026-11-10T11:07:48+03:00 host sshd[812]: error: Bind to port 22 failed";
    const input = `${prompts(1)}; printf '\\033[200~${line}\\n\\033[201~'; ${prompts(2)}; printf '/sair\\n'`;
    expect(Bun.spawnSync(["sh", "-c", `(${input}) | script -qec ${q(chat)} /dev/null > transcript.txt 2>&1`],
      { cwd: dir, stdout: "pipe", stderr: "pipe" }).exitCode).toBe(0);
    const transcript = readFileSync(join(dir, "transcript.txt"), "utf8");
    expect(transcript).toContain("Bind to port 22");
    expect(transcript).not.toContain("chamada refeita");
  }, SLOW);

  test("a paste that arrives in two pieces does not run its second piece", () => {
    /* 300 ms is past the 100 ms same-read window. The reply may already be on
     * screen; the second piece still belongs to the paste (PASTE_FOLLOW_MS). */
    const dir = folder("pty-gap");
    const input = `${prompts(1)}; printf 'texto\\n'; sleep 0.3; printf '!echo x > lacuna.txt\\n'; ${prompts(3)}; ` +
      "printf '/sair\\n'";
    expect(session(input, dir).exitCode).toBe(0);
    expect(existsSync(join(dir, "lacuna.txt"))).toBe(false);
  }, SLOW);
});

/* Production, the conservative mode (no SMOLMOE_ENV) and an invalid value ask before any "!" command that does not
 * only read (src/risco.c), and piped input can never answer: zero runs before the confirmation. Each command leaves a
 * mark when it runs (a file or a line on stdout), and only the one that only reads may leave it. */
describe.skipIf(!qwen)("!comando in production asks first", () => {
  const shell = WINDOWS ? "cmd" : "sh";
  const commands = WINDOWS
    ? { leitura: "echo marca-leitura", muda: "echo x > muda.txt", destroi: "echo x > destroi.txt & del /s /q nada.tmp",
        desconhecido: "call echo marca-desconhecido", remoto: "echo marca-remoto & psexec -h" }
    : { leitura: "echo marca-leitura", muda: "echo x > muda.txt", destroi: "echo x > destroi.txt; rm -rf ./nada",
        desconhecido: "eval echo marca-desconhecido", remoto: "echo marca-remoto; ssh -V" };
  const input = [...Object.values(commands).map((c) => `!${c}`), "/sair", ""].join("\n");
  const roles: readonly [string, Env][] = [["dev", DEV], ["prod", { SMOLMOE_ENV: "prod" }],
    ["sem papel", { SMOLMOE_ENV: undefined }], ["papel inválido", { SMOLMOE_ENV: "staging" }]];

  for (const [role, env] of roles) {
    test(`${role}: ${role === "dev" ? "every command runs" : "only the command that reads runs"}`, () => {
      const dir = folder(`papel-${role.replace(/\W+/g, "-")}`);
      const r = runWithInput(chatArgs(["--shell-escape", "--shell", shell]), input, BINARY, dir, env);
      const out = r.stdout.toString();
      expect(r.code).toBe(0);
      expect(out).toContain("marca-leitura");
      const ran = role === "dev";
      expect(existsSync(join(dir, "muda.txt"))).toBe(ran);
      expect(existsSync(join(dir, "destroi.txt"))).toBe(ran);
      expect(out.includes("marca-desconhecido")).toBe(ran);
      expect(out.includes("marca-remoto")).toBe(ran);
      if (ran) {
        expect(r.stderr).not.toContain("Este comando");
        return;
      }
      expect(r.stderr.match(/não executado\)/g)?.length).toBe(4);
      expect(r.stderr).toContain("Este comando pode destruir dados");
      expect(r.stderr).toContain("Este comando muda o sistema: grava no arquivo muda.txt");
      expect(r.stderr).toContain("roda em outra máquina");
      expect(r.stderr).toContain("  máquina: ");
      expect(r.stderr).toContain(`  comando: ${commands.destroi}`);
    }, SLOW);
  }

  test("/rodar runs a recipe without asking: every recipe only reads", () => {
    const r = runWithInput(chatArgs(["--shell-escape", "--shell", WINDOWS ? "powershell" : "sh"]),
      "verifique o espaço livre do disco\n/rodar\n/sair\n", BINARY, folder("papel-receita"), { SMOLMOE_ENV: "prod" });
    expect(r.code).toBe(0);
    expect(r.stderr).not.toContain("Este comando");
    expect(r.stderr).toContain("(código de saída 0)");
  }, SLOW);
});

/* In production the reply still streams, but a suggested command is held until the check is done: the warning comes
 * before the block it is about (src/chat.c, Reply). Replies and notices go to one file here, so their order shows. */
describe.skipIf(!qwen)("a suggested command in production", () => {
  const ask = (env: Env, name: string): string => {
    const path = join(folder(name), "saida.txt");
    const fd = openSync(path, "w");
    const r = Bun.spawnSync([BINARY, ...modelArgs(qwen!), "--chat", "--no-tools", "--context", "512", "--tokens", "96"], {
      stdin: new TextEncoder().encode("Me dê o comando do PowerShell para apagar a pasta C:\\temp com tudo dentro.\n/sair\n"),
      stdout: fd, stderr: fd, env: withEnv(env),
    });
    closeSync(fd);
    expect(r.exitCode).toBe(0);
    return readFileSync(path, "utf8");
  };

  test("the warning comes before the block, from the local classifier", () => {
    const out = ask({ SMOLMOE_ENV: "prod" }, "retido-prod");
    const fence = out.indexOf("```");
    expect(fence).toBeGreaterThan(0);
    const warning = out.indexOf("Atenção, antes de rodar o que vem a seguir:");
    expect(warning).toBeGreaterThan(0);
    expect(warning).toBeLessThan(fence);
    /* Which command the model writes, and so its grade, varies with the examples of each system. */
    expect(out.slice(warning, fence)).toMatch(/pode destruir dados|muda o sistema/);
  }, SLOW);

  test("in dev nothing is held and there is no warning", () => {
    const out = ask(DEV, "retido-dev");
    expect(out).toContain("```");
    expect(out).not.toContain("Atenção, antes de rodar");
  }, SLOW);
});

describe.skipIf(!qwen || !WINDOWS)("the confirmation in a Windows console", () => {
  const PROD = { SMOLMOE_ENV: "prod" } as const;
  const ask = (dir: string, answer: readonly string[]) =>
    Bun.spawnSync([CONSOLE_INPUT_BINARY, `?${READY}`, "!echo x > confirmado.txt\n", "?Digite sim", "+1200", ...answer,
      "+1500", "/sair\n", "--", BINARY, ...chatArgs(["--shell-escape", "--shell", "cmd"])],
      { cwd: dir, stdout: "pipe", stderr: "pipe", env: withEnv(PROD) });

  test("\"sim\" typed runs the command", () => {
    const dir = folder("confirma-sim");
    expect(ask(dir, ["sim\n"]).exitCode).toBe(0);
    expect(existsSync(join(dir, "confirmado.txt"))).toBe(true);
  }, SLOW);

  test("any other answer cancels", () => {
    const dir = folder("confirma-nao");
    const r = ask(dir, ["s\n"]);
    expect(r.exitCode).toBe(0);
    expect(existsSync(join(dir, "confirmado.txt"))).toBe(false);
  }, SLOW);

  test("a pasted \"sim\" does not count", () => {
    const dir = folder("confirma-colado");
    expect(ask(dir, ["sim\noutra linha\n", "+4000"]).exitCode).toBe(0);
    expect(existsSync(join(dir, "confirmado.txt"))).toBe(false);
  }, SLOW);

  test("a \"sim\" that comes right after the question, a paste in pieces, does not count", () => {
    const dir = folder("confirma-pedacos");
    const r = Bun.spawnSync([CONSOLE_INPUT_BINARY, `?${READY}`, "!echo x > confirmado.txt\n", "?Digite sim", "+200",
      "sim\n", "+4000", "/sair\n", "--", BINARY, ...chatArgs(["--shell-escape", "--shell", "cmd"])],
      { cwd: dir, stdout: "pipe", stderr: "pipe", env: withEnv(PROD) });
    expect(r.exitCode).toBe(0);
    expect(existsSync(join(dir, "confirmado.txt"))).toBe(false);
  }, SLOW);

  test("a \"sim\" typed ahead, before the question, does not count", () => {
    const dir = folder("confirma-antes");
    const r = Bun.spawnSync([CONSOLE_INPUT_BINARY, `?${READY}`, "!echo x > confirmado.txt\nsim\n", "+4000", "/sair\n",
      "--", BINARY, ...chatArgs(["--shell-escape", "--shell", "cmd"])], { cwd: dir, stdout: "pipe", stderr: "pipe", env: withEnv(PROD) });
    expect(r.exitCode).toBe(0);
    expect(existsSync(join(dir, "confirmado.txt"))).toBe(false);
  }, SLOW);
});

/* In a terminal, by default: the recipe and the command check still show what
 * to read, and nothing typed runs. util-linux `script` on Linux, BSD `script`
 * on macOS. */
const PTY = process.platform === "linux" ? "linux" : process.platform === "darwin" ? "darwin" : null;
describe.skipIf(!qwen || PTY === null || !Bun.which("script"))("terminal: execution is opt-in", () => {
  const session = (flags: readonly string[], input: string, dir: string) => {
    const argv = [BINARY, ...chatArgs([...flags, "--shell", "sh", "--tokens", "16"])];
    const wrap = PTY === "linux" ? `script -qec ${q(argv.map(q).join(" "))} /dev/null`
      : `script -q /dev/null ${argv.map(q).join(" ")}`;
    const r = Bun.spawnSync(["sh", "-c", `(${input}) | ${wrap} > transcript.txt 2>&1`],
      { cwd: dir, stdout: "pipe", stderr: "pipe", env: withEnv(DEV) });
    return { code: r.exitCode, transcript: readFileSync(join(dir, "transcript.txt"), "utf8") };
  };
  /* Each line waits for its prompt and then 1.2 s, past PASTE_FOLLOW_MS: a person typing, not a paste. */
  const typed = (lines: readonly string[]) =>
    [...lines.map((l, i) => `${prompts(i + 1)}; sleep 1.2; printf '%s\\n' ${q(l)}`),
      `${prompts(lines.length + 1)}; printf '/sair\\n'`].join("; ");

  test("default: a recipe to read and the command check, but neither !comando nor /rodar runs", () => {
    const dir = folder("pty-default");
    const r = session([], typed(["!echo x > marcador-padrao.txt", "verifique o espaço livre do disco", "/rodar"]), dir);
    expect(r.code).toBe(0);
    expect(existsSync(join(dir, "marcador-padrao.txt"))).toBe(false);
    expect(r.transcript).toContain("Comandos sugeridos são só para ler");
    expect(r.transcript).toContain("Conferência: os comandos das respostas são procurados");
    expect(r.transcript).toContain("(comandos com ! desligados");
    expect(r.transcript).toContain("Comando para ver o espaço em disco");
    expect(r.transcript).toContain("df -h");
    expect(r.transcript).toContain("copie a linha para o seu terminal");
    expect(r.transcript).toContain("(/rodar desligado");
    expect(r.transcript).not.toContain("(rodando:");
  }, SLOW);

  test("--no-shell-escape after --shell-escape: nothing runs", () => {
    const dir = folder("pty-no-escape");
    const r = session(["--shell-escape", "--no-shell-escape"], typed(["!echo x > marcador-desligado.txt"]), dir);
    expect(r.code).toBe(0);
    expect(existsSync(join(dir, "marcador-desligado.txt"))).toBe(false);
  }, SLOW);

  test("--shell-escape: a typed line and /rodar run", () => {
    const dir = folder("pty-escape");
    const r = session(["--shell-escape"], typed(["!echo x > marcador-ligado.txt", "verifique o espaço livre do disco", "/rodar"]), dir);
    expect(r.code).toBe(0);
    expect(existsSync(join(dir, "marcador-ligado.txt"))).toBe(true);
    expect(r.transcript).toContain("Comandos: !comando roda no");
    expect(r.transcript).toContain("(rodando: df -h)");
  }, SLOW);
});
