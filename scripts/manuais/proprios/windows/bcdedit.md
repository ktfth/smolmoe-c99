# bcdedit

> Mostra e altera a configuração de inicialização do Windows (rode como administrador).

- Lista as entradas de inicialização:

`bcdedit /enum`

- Guarda uma cópia da configuração antes de mexer:

`bcdedit /export <C:\backup\bcd>`

- Restaura a configuração a partir da cópia:

`bcdedit /import <C:\backup\bcd>`

- Muda para 10 segundos a espera do menu de inicialização:

`bcdedit /timeout 10`
