# get-netadapter

> Mostra os adaptadores de rede.

- Lista os adaptadores de rede com estado e velocidade:

`Get-NetAdapter`

- Lista só os adaptadores de rede conectados:

`Get-NetAdapter | Where-Object Status -eq 'Up'`
