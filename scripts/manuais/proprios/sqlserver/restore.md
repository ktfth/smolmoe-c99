# restore

> Restaura um banco de dados a partir de um backup.

- Confere se o arquivo de backup está legível, sem restaurar:

`RESTORE VERIFYONLY FROM DISK = N'<C:\backup\banco.bak>';`

- Lista os arquivos que estão dentro do backup:

`RESTORE FILELISTONLY FROM DISK = N'<C:\backup\banco.bak>';`

- Restaura o banco de dados com outro nome, sem tocar no original:

`RESTORE DATABASE [<banco_copia>] FROM DISK = N'<C:\backup\banco.bak>' WITH MOVE N'<arquivo_logico>' TO N'<C:\dados\copia.mdf>', MOVE N'<log_logico>' TO N'<C:\dados\copia.ldf>', STATS = 10;`

- Restaura por cima do banco de dados existente (apaga o conteúdo atual):

`RESTORE DATABASE [<banco>] FROM DISK = N'<C:\backup\banco.bak>' WITH REPLACE, STATS = 10;`
