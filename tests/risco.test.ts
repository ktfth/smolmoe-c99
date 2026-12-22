/**
 * The change list the risk classifier carries (src/risco_lista.inc) is the one in the tree: the frozen list of the
 * maintenance eval plus kit/lista-mudanca-acrescimos.tsv, written by scripts/gen-risco-lista.ts. The classifier's
 * own cases are in tests/test_risco.c (make test-unit); tests/regex.test.ts checks every line against JavaScript.
 */
import { expect, test } from "bun:test";
import { readFileSync } from "node:fs";
import { join } from "node:path";

import { gerar } from "../scripts/gen-risco-lista";
import { ROOT } from "./support/run";

test("src/risco_lista.inc is what scripts/gen-risco-lista.ts writes from the lists", () => {
  const noArquivo = readFileSync(join(ROOT, "src", "risco_lista.inc"), "utf8").replace(/\r\n/g, "\n");
  expect(noArquivo).toBe(gerar());
});
