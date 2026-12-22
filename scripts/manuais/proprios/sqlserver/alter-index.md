# alter-index

> Reconstrói, reorganiza ou desativa índices.

- Reconstrói um índice:

`ALTER INDEX [<indice>] ON [dbo].[<tabela>] REBUILD;`

- Reconstrói todos os índices de uma tabela:

`ALTER INDEX ALL ON [dbo].[<tabela>] REBUILD;`

- Reorganiza um índice com pouca fragmentação, sem travar a tabela:

`ALTER INDEX [<indice>] ON [dbo].[<tabela>] REORGANIZE;`
