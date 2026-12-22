# pg_stat_activity

> Mostra as conexões e as consultas em execução.

- Lista as consultas em execução, da mais demorada para a mais nova:

`SELECT pid, usename, state, now() - query_start AS duracao, query FROM pg_stat_activity WHERE state <> 'idle' ORDER BY query_start;`

- Lista as sessões travadas e quem está causando o bloqueio:

`SELECT pid, pg_blocking_pids(pid) AS bloqueada_por, query FROM pg_stat_activity WHERE cardinality(pg_blocking_pids(pid)) > 0;`

- Cancela a consulta de uma sessão, sem derrubar a conexão:

`SELECT pg_cancel_backend(<pid>);`

- Derruba uma conexão:

`SELECT pg_terminate_backend(<pid>);`
