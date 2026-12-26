/** The readers of manuais/todos.smman's other sources (scripts/manuais/extrair.ts) and how the sources are joined. */
import { describe, expect, test } from "bun:test";

import { chaveDe, comandoUnico, lerCheat, lerMicrosoft, lerPostgres, resumir, semComentarios, sqlEmUmaLinha } from "../scripts/manuais/extrair";
import { type Entrada, gerar } from "../scripts/manuais/gen";
import { comPais, somar } from "../scripts/manuais/todos";

const comandos = (p: { exemplos: readonly { comando: string }[] } | null) => p?.exemplos.map((x) => x.comando) ?? [];

describe("SQL in one line", () => {
  test("comments go, quoted text stays", () => {
    expect(sqlEmUmaLinha("SELECT '--x', [a--b] -- fim\nFROM t /* a /* b */ c */ WHERE x = 1")).toBe("SELECT '--x', [a--b] FROM t WHERE x = 1;");
    expect(semComentarios("SELECT 'a\nb'")).toBeNull();      /* joining would change the value */
    expect(semComentarios("SELECT 1 /* aberto")).toBeNull();
  });
  test("GO and USE go; batches are joined only when that keeps their meaning", () => {
    expect(sqlEmUmaLinha("USE master;\nGO\nEXEC sp_who;\nGO\n")).toBe("EXEC sp_who;");
    expect(sqlEmUmaLinha("DBCC CHECKDB\nGO\nSELECT 1\nGO")).toBe("DBCC CHECKDB; SELECT 1;");
    expect(sqlEmUmaLinha("DROP VIEW v;\nGO\nCREATE VIEW v AS SELECT 1 a;\nGO")).toBeNull();
    expect(sqlEmUmaLinha("SELECT 1\nGO 5")).toBeNull();
  });
});

describe("one command per example", () => {
  test("prompts and output go, several commands or a script are left out", () => {
    expect(comandoUnico("PS C:\\> Get-Service\n\nStatus Name\nRunning x", "powershell")).toBe("Get-Service");
    expect(comandoUnico("Get-Service |\n  Where-Object Status -eq 'Stopped'", "powershell")).toBe("Get-Service | Where-Object Status -eq 'Stopped'");
    expect(comandoUnico("Get-Service `\n  -Name x", "powershell")).toBe("Get-Service -Name x");
    expect(comandoUnico("$a = 1\nGet-Item $a", "powershell")).toBeNull();
    expect(comandoUnico("sfc /scannow\nchkdsk c:", "windows")).toBeNull();
  });
  test("descriptions lose what only introduces the block", () => {
    expect(resumir("To restore the DACLs, type:")).toBe("Restore the DACLs");
    expect(resumir("sys.dm_x returns rows.")).toBe("sys.dm_x returns rows");
  });
});

describe("pages", () => {
  test("Transact-SQL: headings describe, includes resolve, the syntax block is no example", () => {
    const md = "---\ntitle: \"BACKUP (Transact-SQL)\"\ndescription: Backs up.\n---\n# BACKUP\n\n## Syntax\n\n```syntaxsql\nBACKUP x\n```\n\n" +
      "## Examples\n\n### A. Back up [!INCLUDE [ssn](../../includes/ssn.md)]\n\n```sql\nBACKUP DATABASE d\nTO DISK = 'x';\nGO\n```\n\n```output\nok\n```\n\n## Related content\n\n```sql\nSELECT 1\n```\n";
    const p = lerMicrosoft(md, "tsql", new Map([["ssn.md", "SQL Server"]]))!;
    expect(chaveDe(p.nome)).toBe("backup");
    expect(p.exemplos.map((x) => [x.descricao, x.comando])).toEqual([["Back up SQL Server", "BACKUP DATABASE d TO DISK = 'x';"]]);
  });
  test("a Windows command without examples shows its one-line syntax", () => {
    const p = lerMicrosoft("---\ndescription: Lists shadows.\n---\n# vssadmin list shadows\n\n## Syntax\n\n```\nvssadmin list shadows [/for=<v>]\n```\n", "windows");
    expect(comandos(p)).toEqual(["vssadmin list shadows [/for=<v>]"]);
  });
  test("PostgreSQL: only SQL statements, entities decoded", () => {
    const pg = (tipo: string) => `<refmiscinfo>${tipo}</refmiscinfo><refname>DELETE</refname><refpurpose>delete rows</refpurpose>` +
      "<refsect1><title>Examples</title><para>Delete old films:\n<programlisting>\nDELETE FROM films WHERE y &lt; 5;\n</programlisting></para></refsect1>";
    expect(lerPostgres(pg("SQL - Language Statements"))!.exemplos[0]).toMatchObject({ descricao: "Delete old films", comando: "DELETE FROM films WHERE y < 5;" });
    expect(lerPostgres(pg("Application"))).toBeNull();
    const curta = "<refmiscinfo>SQL - Language Statements</refmiscinfo><refname>CREATE FUNCTION</refname><refpurpose>x</refpurpose><synopsis>\nDROP <replaceable>name</replaceable>\n</synopsis>";
    expect(comandos(lerPostgres(curta))).toEqual(["DROP name"]);
    expect(chaveDe(lerPostgres(curta)!.nome)).toBe("create-function");
  });
  test("PostgreSQL: the psql table after a statement goes, the SQL stays", () => {
    const pg = (bloco: string) => comandos(lerPostgres("<refmiscinfo>SQL - Language Statements</refmiscinfo><refname>SELECT</refname><refpurpose>retrieve rows</refpurpose>" +
      `<refsect1><title>Examples</title><para>Join the tables:\n<programlisting>\n${bloco}\n</programlisting></para></refsect1>`));
    /* ref/select.sgml */
    const select = "SELECT f.title, f.did, d.name, f.date_prod, f.kind\n    FROM distributors d JOIN films f USING (did);";
    const tabela = "       title       | did |     name     | date_prod  |   kind\n-------------------+-----+--------------+------------+----------\n" +
      " The Third Man     | 101 | British Lion | 1949-12-23 | Drama\n The African Queen | 101 | British Lion | 1951-08-11 | Romantic\n ...";
    const linha = "SELECT f.title, f.did, d.name, f.date_prod, f.kind FROM distributors d JOIN films f USING (did);";
    expect(pg(`${select}\n\n${tabela}`)).toEqual([linha]);
    expect(pg(`${select}\n${tabela}\n(2 rows)`)).toEqual([linha]);
    expect(pg(`SELECT 1;\n${select}\n\n${tabela}`)).toEqual([`SELECT 1; ${linha}`]);
    /* controls: literals, | operators, a ---+--- comment and several statements are SQL */
    expect(pg("SELECT 'a; | b', '---+---'\n    FROM t;\n\nSELECT x | y\n---------+---\n    FROM u;\nCOMMIT;"))
      .toEqual(["SELECT 'a; | b', '---+---' FROM t; SELECT x | y FROM u; COMMIT;"]);
    /* SQL after the table: the script is not cut short */
    expect(pg(`${select}\n\n${tabela}\n\nCOMMIT;`)[0]).toEndWith("COMMIT;");
  });
  test("cheat: a description and one command", () => {
    expect(comandos(lerCheat("x", "---\ntags: [a]\n---\n# Um\nx 1\n\n# Dois\nx 2\nx 3\n\nx 4\n"))).toEqual(["x 1"]);
  });
  test("chaveDe", () => {
    expect(["DBCC CHECKDB (Transact-SQL)", "sys.sp_who (Transact-SQL)", "sys.dm_exec_requests (Transact-SQL)"].map(chaveDe))
      .toEqual(["dbcc-checkdb", "sp_who", "sys.dm_exec_requests"]);
  });
});

describe("joining the sources", () => {
  const e = (chave: string, plataforma: Entrada["plataforma"], fonte: string, comando = chave): Entrada =>
    ({ chave, plataforma, fonte, traduzida: false, pagina: { nome: chave, descricao: "d", exemplos: [{ descricao: "Create it", comando, forma: comando }] } });
  test("the first source keeps a page; a common/ one gives way to any system's", () => {
    const got = somar([e("sfc", "windows", "a")], [e("sfc", "windows", "b"), e("icacls", "windows", "b")], [e("sfc", "common", "c")], [e("sfc", "postgres", "d")]);
    expect(got.map((x) => `${x.chave}/${x.plataforma}/${x.fonte}`)).toEqual(["icacls/windows/b", "sfc/windows/a", "sfc/postgres/d"]);
  });
  test("a command with only subcommand pages gets one of its own", () => {
    const got = comPais([e("manage-bde-on", "windows", "m", "manage-bde -on C:"), e("manage-bde-off", "windows", "m", "manage-bde -off C:")]);
    expect(got.at(-1)).toMatchObject({ chave: "manage-bde" });
    expect(got.at(-1)!.pagina.exemplos).toHaveLength(2);
  });
  test("SMMAN2 records the source", () => {
    expect(gerar([e("delete", "postgres", "PG")], "c", new Set(), 10, 1, { glossario: {} })).toContain("@delete\tpostgres\tn\tPG\td\n");
  });
});
