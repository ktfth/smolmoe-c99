# dism

> Repara e altera a imagem do Windows (rode como administrador).

- Verifica se a imagem do Windows foi marcada como corrompida:

`dism /Online /Cleanup-Image /CheckHealth`

- Procura corrupção na imagem do Windows (demora mais):

`dism /Online /Cleanup-Image /ScanHealth`

- Repara a imagem do Windows, baixando os arquivos do Windows Update:

`dism /Online /Cleanup-Image /RestoreHealth`

- Limpa versões antigas dos componentes para liberar espaço em disco:

`dism /Online /Cleanup-Image /StartComponentCleanup`

- Lista os recursos opcionais do Windows:

`dism /Online /Get-Features /Format:Table`

- Lista os drivers instalados que não vieram com o Windows:

`dism /Online /Get-Drivers /Format:Table`
