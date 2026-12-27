# Compilação

Prepare as dependências, compile o runtime e rode os testes com os alvos do Makefile.

## Obter o código

```bash
git clone https://github.com/ktfth/smolmoe-c99.git
cd smolmoe-c99
git checkout 11f25e47e7d0b19dadd5e428c993ff56af73a6d7
```

## Requisitos

- **Windows:** MSYS2 UCRT64 (`mingw-w64-ucrt-x86_64-gcc`) e `make` (funciona direto no PowerShell, `cmd`, Git Bash ou MSYS2).
- **Linux:** `gcc` ou `clang`, `make` (para a GUI: `g++`, `pkg-config`, `libglfw3-dev`).
- **macOS:** Xcode Command Line Tools (para a GUI: `brew install glfw`).
- **Testes e Scripts:** [Bun](https://bun.sh) (e `zig 0.13` apenas para compilar os alvos WebAssembly).

## Alvos do Makefile

```sh
make                 # Compila build/smolmoe, build/smolmoe-bundle e build/smolmoe-quantize
make gui             # Compila a janela nativa em build/smolmoe-gui
make release         # Binários otimizados e estáticos em build/release/
make all-models      # Empacota todos os executáveis autocontidos em dist/
make test            # Roda testes unitários em C + suíte de integração no Bun
make sanitize        # Roda toda a suíte sob AddressSanitizer + UndefinedBehaviorSanitizer (Linux/macOS)
make fuzz            # libFuzzer de `modelfile`, do tokenizador e da config, por alguns segundos (Clang)
make bench           # Executa o benchmark padrão (scripts/bench.ts)
make help            # Lista todos os atalhos em português
```

## Estrutura do Repositório

```text
src/          Runtime em C99 com extensões GCC/Clang (plataforma, compat.h, kernels SIMD, modelo, tokenizers, ferramentas, engine e CLI)
gui/          Interface gráfica em C++17 com Dear ImGui (Win32 + Direct3D 11 / GLFW + OpenGL 3)
web/          Aplicação web em TypeScript sobre o build WebAssembly (WASI + SIMD128)
scripts/      Conversor de modelos Hugging Face (convert.ts), download, benchmark e avaliação (Bun)
tests/        Testes unitários em C e testes de integração / paridade numérica em TypeScript
docs/         Documentação detalhada de arquitetura, formato binário, modelos e decisões
```



[Documentação](https://smolmoe-c99.aldeia-viva.com.br/compilacao/) · [Fonte](https://github.com/ktfth/smolmoe-c99/blob/11f25e47e7d0b19dadd5e428c993ff56af73a6d7/README.md)
