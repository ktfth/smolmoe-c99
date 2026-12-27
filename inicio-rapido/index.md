# Início rápido

Abra seu primeiro chat local em português com o Qwen2.5 em um executável único, sem instalar Python nem configurar uma GPU.

## Escolha o seu sistema

O pacote **qwen-pt** inclui o Qwen2.5-0.5B Instruct Q8 e o motor de chat. Separe cerca de 560 MB para o arquivo. Para usar uma janela no Windows, [baixe a versão gráfica](https://github.com/ktfth/smolmoe-c99/releases/download/v0.6.0/qwen-pt-gui-windows-x64.exe) e abra o arquivo após conferir a integridade.

Os exemplos abaixo usam curl no terminal e baixam a versão v0.6.0. Use Linux x64, macOS Intel ou Apple Silicon, Windows x64 ou Termux em Android ARM64. No Linux ARM64, siga os comandos do Termux. Antes de executar o arquivo, [confira o SHA-256](https://smolmoe-c99.aldeia-viva.com.br/instalacao/#conferir-os-arquivos).

## Linux

```bash
curl -fLO https://github.com/ktfth/smolmoe-c99/releases/download/v0.6.0/qwen-pt-linux-x64
chmod +x qwen-pt-linux-x64
./qwen-pt-linux-x64
```

## macOS

```bash
curl -fLO https://github.com/ktfth/smolmoe-c99/releases/download/v0.6.0/qwen-pt-macos
chmod +x qwen-pt-macos
./qwen-pt-macos
```

## Windows

```powershell
curl.exe -fLO https://github.com/ktfth/smolmoe-c99/releases/download/v0.6.0/qwen-pt-windows-x64.exe
.\qwen-pt-windows-x64.exe
```

## Termux

```bash
cd ~
curl -fLO https://github.com/ktfth/smolmoe-c99/releases/download/v0.6.0/qwen-pt-linux-arm64
chmod +x qwen-pt-linux-arm64
./qwen-pt-linux-arm64
```

## Primeira conversa

Quando o chat abrir, digite “Explique em duas frases como funciona a fotossíntese”. Espere o fim da resposta. Use **/limpar** para reiniciar a conversa e **/sair** para encerrar o processo.

Para gerar uma única resposta no Linux x64, rode o exemplo abaixo. Nos outros sistemas, substitua o nome do executável pelo que você baixou.

```bash
./qwen-pt-linux-x64 --chat --prompt "Qual é a capital do Brasil?"
```

## Se algo falhar

- **Permissão negada**. Verifique o comando chmod e o diretório de execução. No Termux, use a pasta pessoal.
- **Formato de executável inválido**. Confira a arquitetura do sistema e baixe o binário correspondente.
- **Arquivo incompleto**. Compare o hash com [SHA256SUMS](https://github.com/ktfth/smolmoe-c99/releases/download/v0.6.0/SHA256SUMS). Se houver divergência, descarte o arquivo e baixe novamente.
- **Pouca memória**. Experimente o [modelo Q5](https://smolmoe-c99.aldeia-viva.com.br/modelos/#variante-q5-menos-memória) com o runtime separado.

[Documentação](https://smolmoe-c99.aldeia-viva.com.br/inicio-rapido/) · [Fonte](https://github.com/ktfth/smolmoe-c99/blob/11f25e47e7d0b19dadd5e428c993ff56af73a6d7/docs/CAMINHOS.md)
