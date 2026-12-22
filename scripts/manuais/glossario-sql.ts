/** More Portuguese -> English words, for the SQL and mobile manuals of todos.smman only: tldr.smman keeps the glossary
 * its blind test ran with. */
export const GLOSSARIO_SQL: Readonly<Record<string, readonly string[]>> = {
  indice: ["index"], indices: ["index", "indexes"], coluna: ["column"], colunas: ["columns"], tabelas: ["tables"],
  visao: ["view"], gatilho: ["trigger"], esquema: ["schema"], restaurar: ["restore"], backup: ["backup", "back"],
  conceder: ["grant"], revogar: ["revoke"], inserir: ["insert"], alterar: ["alter", "change", "modify"],
  adicionar: ["add"], funcao: ["function"], procedimento: ["procedure"], procedure: ["procedure"], papel: ["role"],
  transacao: ["transaction"], bloqueio: ["lock", "blocking"], bloqueios: ["locks", "blocking"], bloqueada: ["blocked", "blocking"],
  travada: ["blocked", "blocking"], estatisticas: ["statistics"], estatistica: ["statistics"], reconstruir: ["rebuild"],
  reorganizar: ["reorganize"], fragmentacao: ["fragmentation"], integridade: ["integrity"], consultas: ["queries", "query"],
  execucao: ["execution", "executing"], plano: ["plan"], restricao: ["constraint"], sequencia: ["sequence"], juntar: ["join"],
  agrupar: ["group"], converter: ["convert"], somar: ["sum"], media: ["average"], linhas: ["rows"], vazio: ["empty"],
  limpar: ["vacuum", "clean", "clear"], analisar: ["analyze"], espera: ["wait"], esperas: ["wait"], sessoes: ["sessions"],
  conexoes: ["connections"], reduzir: ["shrink"], encolher: ["shrink"], unico: ["unique"], unica: ["unique"],
  exportar: ["export", "copy"], importar: ["import", "copy"], aplicativo: ["app", "package"], aplicativos: ["apps", "packages"],
  tela: ["screen", "screenshot"], gravar: ["record"], reparar: ["repair"], permissoes: ["permissions", "grant"], permissao: ["grant", "privilege"], leitura: ["select", "read"],
  apagar: ["drop"], excluir: ["drop"], dar: ["grant"], listar: ["list"], captura: ["screenshot", "capture"], print: ["screenshot"],
  trabalho: ["job"], tarefas: ["tasks"], servicos: ["services"], eventos: ["events"], evento: ["event"],
};
