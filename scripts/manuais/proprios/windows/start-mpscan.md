# start-mpscan

> Procura vírus com o Microsoft Defender.

- Faz uma verificação rápida:

`Start-MpScan -ScanType QuickScan`

- Faz uma verificação completa:

`Start-MpScan -ScanType FullScan`

- Verifica uma pasta:

`Start-MpScan -ScanType CustomScan -ScanPath <C:\caminho\da\pasta>`
