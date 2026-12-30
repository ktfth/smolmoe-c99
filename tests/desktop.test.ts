/**
 * The desktop window (make gui): its model layer with a real model
 * (tests/test_desktop.c on src/desktop.c: stopping a reply, rolling back a
 * stopped tool call, the files it refuses) and the window program's command
 * line. Drawing and input were checked by hand (docs/DESKTOP.md).
 */
import { afterAll, describe, expect, test } from "bun:test";
import { copyFileSync, existsSync, mkdirSync, readdirSync, statSync } from "node:fs";
import { join } from "node:path";

import { convertQwen3Moe } from "../scripts/hf/qwen3moe";
import { writeQwen3MoeSynthetic } from "../scripts/hf/synthetic";
import { BUNDLE_BINARY, bundledModel, DESKTOP_TEST_BINARY, GUI_BINARY, modelArgs, ROOT, run, tempDir } from "./support/run";

const SLOW = Number(process.env.SMOLMOE_SLOW_MS ?? 180_000);
const qwen = bundledModel("qwen2.5-0.5b-instruct", "tokenizer.qbp");
const stories = join(ROOT, "models", "tinystories-15m");
const haveStories = ["model.smoe", "config.ini", "tokenizer.spb"].every((f) => existsSync(join(stories, f)));
const guiBuilt = existsSync(GUI_BINARY);
const work = tempDir("desktop");
afterAll(() => work.dispose());

test("the window program is present where CI expects it", () => {
  if (process.env.SM_EXPECT_GUI === "1") expect(guiBuilt).toBe(true);
});

test.skipIf(!qwen || !haveStories)("model layer: stopping replies, refusing files and a model inside another file, with Qwen", () => {
  /* A bare .smoe without config.ini beside it, and TinyStories (no chat template) with its files. */
  mkdirSync(join(work.path, "bare"));
  mkdirSync(join(work.path, "stories"));
  copyFileSync(join(stories, "model.smoe"), join(work.path, "bare", "model.smoe"));
  for (const f of ["model.smoe", "config.ini", "tokenizer.spb"]) copyFileSync(join(stories, f), join(work.path, "stories", f));
  /* A single-file Qwen, which test_desktop.c stores inside a fake APK (an asset read through offset and length). */
  const single = join(work.path, "qwen-unico.smoe");
  const bundled = run([...modelArgs(qwen!), "--out", single], BUNDLE_BINARY);
  expect(bundled.code).toBe(0);
  const result = run([qwen!.model, work.path, single], DESKTOP_TEST_BINARY);
  expect(result.stderr).toBe("");
  expect(result.stdout.toString()).toContain("desktop tests passed (with a model)");
  expect(result.code).toBe(0);
}, SLOW);

/* No real model needed: a synthetic checkpoint whose "~" token overflows. */
test("model layer: a turn that fails rolls back, and the next message is answered", async () => {
  const src = join(work.path, "poison-src"), out = join(work.path, "poison");
  writeQwen3MoeSynthetic(src, 4, (c) => { c.max_position_embeddings = 4096; }, { poisonChar: "~" });
  await convertQwen3Moe({ source: src, output: out, container: "v3", threads: 2, pinned: false, log: () => {} });
  const home = join(work.path, "home");
  mkdirSync(home);
  const userCache = { HOME: home, XDG_CACHE_HOME: home, LOCALAPPDATA: home, USERPROFILE: home, SMOLMOE_KV_CACHE: undefined };
  const failedTurn = () => {
    const result = run(["--failed-turn", join(out, "model.smoe")], DESKTOP_TEST_BINARY, userCache);
    expect(result.stderr).toBe("");
    expect(result.stdout.toString()).toContain("desktop failed-turn test passed");
    expect(result.code).toBe(0);
    return readdirSync(join(home, "smolmoe")).sort()
      .map((name) => [name, statSync(join(home, "smolmoe", name), { bigint: true }).mtimeNs] as const);
  };
  /* The window, unlike the terminal, fills the user cache directory by default (the identity and the
   * record), and the next start reads both instead of writing them again. */
  const kept = failedTurn();
  expect(kept.map(([name]) => name.startsWith("id-")).sort()).toEqual([false, true]);
  expect(failedTurn()).toEqual(kept);
}, SLOW);

describe.skipIf(!guiBuilt)("window program", () => {
  test("--version and --help print without opening a window", () => {
    const version = run(["--version"], GUI_BINARY);
    expect(version.code).toBe(0);
    expect(version.stdout.toString()).toMatch(/^smolmoe-gui \d+\.\d+\.\d+\n$/);
    const help = run(["--help"], GUI_BINARY).stdout.toString();
    for (const option of ["--context", "--threads", "--manual", "MODELO.smoe"]) expect(help).toContain(option);
  });

  test("a bad command line fails on stderr before any window", () => {
    for (const [args, message] of [
      [["--threads", "0"], "--threads must be positive"],
      [["--context"], "missing argument for --context"],
      [["--nada"], "unknown option: --nada"],
      [["a.smoe", "b.smoe"], "only one model file"],
      [["--manual", "a.smoe"], "--manual needs no model file"],
    ] as const) {
      const result = run(args, GUI_BINARY);
      expect(result.code).toBe(1);
      expect(result.stderr).toContain(message);
    }
  });
});
