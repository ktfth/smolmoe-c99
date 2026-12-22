# pg_database_size

> Mostra o tamanho dos bancos de dados e das tabelas.

- Mostra o tamanho de cada banco de dados:

`SELECT datname, pg_size_pretty(pg_database_size(datname)) FROM pg_database ORDER BY pg_database_size(datname) DESC;`

- Mostra as dez maiores tabelas, com os índices:

`SELECT relid::regclass AS tabela, pg_size_pretty(pg_total_relation_size(relid)) FROM pg_stat_user_tables ORDER BY pg_total_relation_size(relid) DESC LIMIT 10;`
