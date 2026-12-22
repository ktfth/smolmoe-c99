# get-physicaldisk

> Mostra os discos físicos e a saúde deles.

- Mostra a saúde de cada disco físico:

`Get-PhysicalDisk | Select-Object FriendlyName, MediaType, HealthStatus, OperationalStatus, Size`

- Mostra desgaste, temperatura e erros de leitura dos discos:

`Get-PhysicalDisk | Get-StorageReliabilityCounter | Select-Object DeviceId, Wear, Temperature, ReadErrorsTotal`

- Lista só os discos com problema:

`Get-PhysicalDisk | Where-Object HealthStatus -ne 'Healthy'`
