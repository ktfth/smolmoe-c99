# Estufa do Pingo

Pingo é um robô jardineiro que cuida de uma semente em um jogo curto feito em Lua com LÖVE. O texto do jogador vai para o Qwen2.5-1.5B-Instruct Q8, que roda localmente no motor C99. Os botões funcionam durante o carregamento e quando o modelo está indisponível. O protótipo foi validado no macOS. Os alvos para Linux estão no `Makefile` e aguardam validação.

[Conceito da estufa e direção de arte](CONCEITO-AVATAR.md)

## Rodar

É preciso o [LÖVE 11](https://love2d.org) e um compilador C.

```sh
make run-avatar
```

| Variável | Para quê | Padrão |
|---|---|---|
| `LOVE` (make) | o programa do LÖVE | `love` no PATH, `/Applications`, `~/Applications`, `build/avatar-tools` |
| `PINGO_MODEL` | o `.smoe` ou a pasta dele | `models/qwen2.5-1.5b-instruct`; se não houver, `build/distillation/qwen2.5-1.5b-instruct` |
| `PINGO_THREADS` | threads do modelo | núcleos físicos |

Os pesos vêm de `make qwen-1.5b-weights` (3,1 GB de download).

## Jogar

Escreva um pedido e tecle Enter, ou use os botões. Tab muda o foco, Espaço ou Enter aciona o botão em foco e Esc cancela o pedido ou a sugestão. A faixa mais clara de cada medidor é a que faz a semente crescer.

## O que o modelo decide

O modelo classifica o pedido em uma das quatro ações da tabela.

| Palavra | Efeito |
|---|---|
| `REGAR`, `ILUMINAR` | Pingo pede confirmação antes de agir |
| `INSPECIONAR` | Pingo descreve a estufa com os números da simulação |
| `AJUDA` | Pingo diz o que sabe fazer |

Qualquer resposta fora da tabela vira um pedido de esclarecimento. A interface usa a ação reconhecida para escolher a fala e a animação correspondentes. Uma ação direta, “Recomeçar” ou Esc cancela o pedido em andamento. A janela usa o número do pedido para descartar respostas atrasadas.

O prompt de sistema é `avatar/manual.txt`. Mude o número da versão na primeira linha ao editá-lo e confira as ações com `build/test-pingo MODELO.smoe avatar/manual.txt`.

## Código

| Arquivo | Papel |
|---|---|
| `avatar/app/simulation.lua`, `game.lua`, `actions.lua` | regras, sem desenho |
| `avatar/app/brain.lua`, `native_transport.lua`, `worker.lua`, `native.lua` | pedidos ao modelo, em uma thread própria |
| `avatar/app/ui.lua`, `scene.lua`, `robot.lua`, `plant.lua`, `shapes.lua`, `theme.lua` | tela |
| `avatar/native/pingo.c` | biblioteca compartilhada sobre `src/desktop.h` |
| `avatar/assets/` | arte da cena e do robô, com desenho em Lua quando um arquivo falta |

## Testar

```sh
make test-avatar                  # regras em Lua e a biblioteca, sem modelo
make smoke-avatar                 # joga um roteiro fixo e grava build/avatar/smoke/*.png
make smoke-avatar PINGO_REAL=1    # um roteiro curto com o modelo de verdade
```
