# repair-volume

> Verifica e repara um volume (rode como administrador).

- Verifica o volume C sem reparar:

`Repair-Volume -DriveLetter C -Scan`

- Corrige rapidamente os erros já encontrados no volume C:

`Repair-Volume -DriveLetter C -SpotFix`

- Tira o volume D do ar e corrige todos os erros:

`Repair-Volume -DriveLetter D -OfflineScanAndFix`
