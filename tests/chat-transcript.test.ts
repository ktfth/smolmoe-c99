import { describe, expect, test } from "bun:test";
import { turnSegments } from "../scripts/chat-transcript";

/* The chat's stderr with piped input: a banner, then before each message a
 * prompt "\n<role> > ", where the notices of that turn follow on its line. */
const transcript = (role: string) =>
  `smolmoe 1.0\n${role} > [ferramenta] calcular: {} -> {"resumo": "34,5"}\n${role} > \n${role} > [ferramenta] data_atual: {} -> {}\n${role} > `;

describe("chat transcript", () => {
  for (const role of ["[dev]", "[PRODUÇÃO]", "[conservador]"])
    test(`splits the stderr at each ${role} prompt`, () => {
      const parts = turnSegments(transcript(role));
      expect(parts.length).toBe(5);
      expect(parts[0]).toBe("smolmoe 1.0");
      expect(parts[1]).toContain("[ferramenta] calcular");
      expect(parts[2]).toBe("");
      expect(parts[3]).toContain("[ferramenta] data_atual");
    });

  test("a notice line is not a prompt", () => {
    expect(turnSegments("a\n[ferramenta] x: y -> {}\n[dev] > b")).toEqual(["a\n[ferramenta] x: y -> {}", "b"]);
  });

  test("the bare prompt of older builds still splits", () => {
    expect(turnSegments("a\n> b\n> c")).toEqual(["a", "b", "c"]);
  });
});
