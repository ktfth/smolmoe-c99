smolmoe como app Android, sem terminal: o chat abre direto com o **Qwen2.5-0.5B-Instruct em Q8** dentro do APK. Funciona sem internet.

## Instalar

1. Baixe `smolmoe-qwen-pt.apk` no celular, por exemplo abrindo esta página no navegador do próprio celular.
2. Abra o arquivo e permita "instalar apps desconhecidos" quando o Android pedir.

Requisitos: Android 10 ou mais novo (API 29+), processador **arm64**, ~1,2 GB livres.

## Avisos

- **Pré-release.** A 0.1.1 foi testada no emulador (Android 16) e num moto g86 5G (Android 15); a 0.1.2 ainda não foi testada num celular.
- O APK é assinado com uma chave de depuração (a mesma da 0.1.0 e da 0.1.1). Por isso o Android ou o Play Protect podem avisar que o app não é verificado.
- A primeira abertura pode levar alguns segundos, enquanto o modelo (530 MB) é mapeado.

## Conferência

SHA-256 de `smolmoe-qwen-pt.apk`:
`@SHA256@`

## Licença do modelo

Os pesos do Qwen2.5-0.5B-Instruct são da Alibaba Cloud, sob a licença Apache 2.0. O texto completo da licença está no arquivo `LICENSE-Qwen.txt`, anexado a este release.

Código-fonte: branch [`feat/apk`](https://github.com/ktfth/smolmoe-c99/tree/feat/apk). Para gerar o APK: `make apk`.

## Mudanças desde a 0.1.1

- **Modo Manual (sem modelo):** botão na tela inicial. Responde a consultas de leitura (versão do kernel e do sistema, espaço livre, tamanho das pastas, processos por CPU ou memória) com um comando fixo, uma explicação curta e a fonte. Nada é executado. "Sair do Manual" volta à tela inicial.
- **Chat mais estável:** traz as correções do `main` (receitas de "pastas que ocupam mais espaço" e "versão do kernel", livro de comandos com catálogos separados para Linux e macOS).
- Para atualizar, instale por cima da versão anterior.
