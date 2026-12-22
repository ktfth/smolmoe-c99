# sys.dm_db_index_physical_stats

> Mostra a fragmentação dos índices.

- Lista a fragmentação dos índices do banco de dados atual:

`SELECT OBJECT_NAME(s.object_id) AS tabela, i.name AS indice, s.avg_fragmentation_in_percent, s.page_count FROM sys.dm_db_index_physical_stats(DB_ID(), NULL, NULL, NULL, 'LIMITED') AS s JOIN sys.indexes AS i ON i.object_id = s.object_id AND i.index_id = s.index_id ORDER BY s.avg_fragmentation_in_percent DESC;`
