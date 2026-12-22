# schtasks

> Cria, lista, executa e apaga tarefas agendadas do Windows.

- Lista as tarefas agendadas com detalhes:

`schtasks /query /fo LIST /v`

- Cria uma tarefa que roda um programa todo dia às 9 horas:

`schtasks /create /tn "<nome da tarefa>" /tr "<C:\caminho\programa.exe>" /sc daily /st 09:00`

- Executa uma tarefa agora:

`schtasks /run /tn "<nome da tarefa>"`

- Apaga uma tarefa agendada:

`schtasks /delete /tn "<nome da tarefa>"`
