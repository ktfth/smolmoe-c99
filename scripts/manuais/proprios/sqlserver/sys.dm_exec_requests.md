# sys.dm_exec_requests

> Mostra as consultas em execução, com esperas e bloqueios.

- Lista as consultas em execução com o texto do SQL:

`SELECT r.session_id, r.status, r.wait_type, r.total_elapsed_time, t.text FROM sys.dm_exec_requests AS r CROSS APPLY sys.dm_exec_sql_text(r.sql_handle) AS t WHERE r.session_id <> @@SPID;`

- Lista as sessões travadas e quem está causando o bloqueio:

`SELECT session_id, blocking_session_id, wait_type, wait_time, wait_resource FROM sys.dm_exec_requests WHERE blocking_session_id <> 0;`
