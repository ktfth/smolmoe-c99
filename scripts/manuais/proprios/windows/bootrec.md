# bootrec

> Repara a inicialização do Windows (só existe no ambiente de recuperação).

- Procura instalações do Windows em todos os discos:

`bootrec /ScanOs`

- Refaz o arquivo de configuração de inicialização (BCD):

`bootrec /RebuildBcd`

- Grava um novo registro mestre de inicialização (MBR) no disco do sistema:

`bootrec /FixMbr`

- Grava um novo setor de inicialização na partição do sistema:

`bootrec /FixBoot`
