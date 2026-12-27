# smolmoe-c99

> O smolmoe é um motor de inferência local para modelos de linguagem pequenos. Escrito em C99 com extensões de GCC e Clang, reúne o programa, os pesos, o tokenizer e a configuração em um executável.

[Documentação](https://smolmoe-c99.aldeia-viva.com.br/) · [Código-fonte](https://github.com/ktfth/smolmoe-c99) · [Chat no navegador](https://smolmoe.aldeia-viva.com.br/)

A versão estável é v0.6.0. A documentação inclui pesquisa e desenvolvimento na [revisão 11f25e4](https://github.com/ktfth/smolmoe-c99/tree/11f25e47e7d0b19dadd5e428c993ff56af73a6d7).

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

## O que é o smolmoe-c99?

O smolmoe é um motor de inferência local para modelos de linguagem pequenos. Escrito em C99 com extensões de GCC e Clang, reúne o programa, os pesos, o tokenizer e a configuração em um executável.

## Preciso de GPU ou Python?

O executável pronto usa a CPU e dispensa GPU, CUDA e Python. Para converter modelos e executar os scripts do projeto, instale o Bun.

## Qual modelo devo baixar primeiro?

Comece pelo qwen-pt com Qwen2.5-0.5B Instruct em Q8. O download tem cerca de 560 MB e o modelo usa aproximadamente 0,6 GB de RAM. A variante Q5 ocupa cerca de 340 MB, com menor uso de memória.

## Posso usar o chat sem internet?

Sim. Depois de baixar o executável com o modelo, você pode conversar offline no terminal ou na janela. No navegador, a primeira abertura precisa baixar a página e os pesos, ou receber um arquivo .smoe local.

## Em quais sistemas o smolmoe funciona?

Há binários para Windows x64, Linux x64 e ARM64 e macOS. No Android, o Termux usa o binário Linux ARM64. A versão WebAssembly roda no navegador.

## Os modelos têm a mesma licença do programa?

O código do smolmoe usa a licença MIT. Os pesos seguem os termos de cada modelo original. Consulte as licenças antes de redistribuir um executável com pesos.

[Documentação](https://smolmoe-c99.aldeia-viva.com.br/) · [Fonte](https://github.com/ktfth/smolmoe-c99/blob/11f25e47e7d0b19dadd5e428c993ff56af73a6d7/README.md)
