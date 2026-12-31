# Modelos

Os pesos são distribuídos separadamente do Git. Para os modelos do release
`models-v1`, cada pasta `models/<nome>/` inclui os
pesos (`model.smoe`), o tokenizer, a `config.ini` e a `provenance.json`. Os dois últimos são versionados.

| Diretório | Modelo | Uso | Tamanho |
|---|---|---|---|
| `models/qwen2.5-0.5b-instruct` | Qwen2.5-0.5B-Instruct, Q8 | Chat em português (`--chat`) | 531 MiB |
| `models/tinystories-15m` | TinyStories 15M (llama2.c), Q8 | Histórias curtas em inglês; testes rápidos | 26 MiB |
| `models/gemma-3-1b-it` | Gemma 3 1B Instruct (Google), Q8 | Chat equilibrado; por conversão (`make gemma-weights`) | ~1,0 GiB |
| `models/gemma-3-270m-it` | Gemma 3 270M Instruct (Google), Q8 | Conversão disponível; pesos ainda sem validação ponta a ponta | ~280 MiB |
| `models/phi-4-mini-instruct` | Phi-4-mini-instruct (Microsoft), Q8 | Chat de mais qualidade, mais lento; só por conversão (opção 2) | 4,0 GiB |
| `models/dolphin3.0-llama3.2-1b` | Dolphin 3.0 Llama 3.2 1B (Cognitive Computations sobre Meta Llama 3.2), Q8 | Chat em inglês (português razoável), arquitetura Llama 3; por conversão (`make dolphin-weights`) | 1,3 GiB (Q5: 810 MiB) |
| `models/deepseek-r1-distill-qwen-1.5b` | DeepSeek-R1-Distill-Qwen-1.5B (DeepSeek sobre Qwen2.5-Math-1.5B), Q8 | Raciocina antes de responder; bom em contas, fraco em fatos em português; sem ferramentas; por conversão (`make deepseek-weights`) e na página web | 1,9 GiB |
| `models/granite-3.1-1b-a400m-instruct` | Granite 3.1 1B A400M Instruct (IBM), Q8 | Mistura de 32 experts, 8 por token: rápido, mas erra mais que o Qwen 1,5B e não deve orientar manutenção; sem ferramentas; por conversão (`make granite-weights`) | 1,4 GiB |
| `models/kimi-k3-0.40b` | Kimi-K3-0.40B Q8 | Continuação de texto para testes com `--prompt` | 417 MiB |

## Kimi K3 0.40B

A variante [inference-optimization/Kimi-K3-0.40B](https://huggingface.co/inference-optimization/Kimi-K3-0.40B)
foi inicializada do zero e treinada em uma coleção pequena de textos repetidos. A continuação abaixo verifica
a implementação. O resultado não mede a qualidade de respostas a perguntas. O [K3 oficial](https://huggingface.co/moonshotai/Kimi-K3)
tem 2,8 trilhões de parâmetros e fica fora deste perfil.

```sh
make kimi-k3
./dist/kimi-k3-0.40b --prompt "The FitnessGram Pacer Test" --tokens 8
# Windows PowerShell
.\dist\kimi-k3-0.40b.exe --prompt "The FitnessGram Pacer Test" --tokens 8
```

Para abrir a [interface gráfica](DESKTOP.md), use `make kimi-k3-gui` ou `make kimi-k3-q5-gui`.
O botão **Manuais** consulta o catálogo local diretamente. Para também incluir o verbete na entrada da
continuação, informe `--manuais manuais/todos.smman` na janela ou no terminal.
Na janela, escolha **Continuação experimental**, **Usar exemplo** e depois **Continuar**. O botão **Perguntar** usa a busca local.

A saída esperada com temperatura zero é ` is a multistage aerobic capacity test`.
Para usar o runtime separado e comparar a saída do kernel escalar com a do otimizado, rode na raiz do projeto

```sh
make kimi-k3-weights
make
./build/smolmoe kimi-k3 --prompt "The FitnessGram Pacer Test" --tokens 8 --profile
make test
```

O alvo de pesos usa Bun para baixar aproximadamente 1,58 GB em `downloads/kimi-k3-0.40b/`.
Ele confere a revisão e os quatro SHA-256 registrados em [provenance.json](../models/kimi-k3-0.40b/provenance.json).
O conversor lê os dados do checkpoint sem executar código Python do repositório remoto. O arquivo de pesos
Q8 ocupa 437.421.968 bytes. O executável empacotado inclui também a configuração e o tokenizer e funciona offline.

Para reduzir o tamanho do executável, `make kimi-k3-q5` converte os pesos Q8 em Q5 e gera
`dist/kimi-k3-0.40b-q5` (cerca de 274 MB, com extensão `.exe` no Windows). O runtime separado aceita
o apelido `kimi-k3-q5`. A quantização pode alterar a continuação em outros prompts.

O perfil permite até 4.096 tokens somando entrada e saída. Usa estado recorrente e cache de atenção em FP32.
Aceita texto simples, sem `--chat`, visão, ferramentas, cache de prefixo persistente ou `--kv-f16`.
Os testes que usam o modelo real rodam quando os pesos e o tokenizer estão presentes.
A [especificação](FORMAT.md#kimi-k3-040b-text-profile) descreve a arquitetura.

Na verificação local, os seis tokens do prompt acima deram a mesma previsão de próximo token em Q8
e numa referência FP32 calculada a partir dos pesos originais. A maior diferença absoluta entre os
logits vencedores foi de aproximadamente 0,029. O [teste de regressão](../tests/kimi.test.ts) confere essas previsões,
os IDs do tokenizer, a contagem de ativações e a igualdade dos logits entre lotes e kernels.
Q5 e Q8 geraram a mesma continuação nos primeiros 20 tokens desse exemplo.

### Avaliação em português brasileiro

A [bateria](../scripts/kimi-pt-br.ts) gera 10 mil entradas únicas com gabarito. São 20 grupos
de 500 casos criados a partir de estruturas de frase reutilizadas. Há 250 exemplos de cada resposta por
grupo. Os casos incluem concordância, crase, acentuação, regência, duração e compreensão de pedidos.
São testes sintéticos de previsão de uma palavra. Eles não medem fluência em conversa nem treinam o modelo.

Para gerar apenas o arquivo `build/avaliacao-pt-br/casos.jsonl`, rode `bun scripts/kimi-pt-br.ts`.
Cada linha contém `id`, `grupo`, `entrada`, `correta` e `alternativa`. Os comandos abaixo usam o
tokenizador nativo. Se faltarem os pesos, o Make pode iniciar o download descrito acima.

```sh
make kimi-pt-br          # confere o texto e as opções dos 10 mil casos
make kimi-pt-br-q5       # avalia todos os casos com o modelo Q5
make kimi-pt-br-q8       # avalia todos os casos com o modelo Q8
```

Após `make kimi-pt-br`, use `bun scripts/kimi-pt-br.ts q8 25` para uma amostra de 400 casos
ou troque `25` por `5` para 2 mil. Para usar `q5`, gere antes os pesos com `make kimi-k3-q5`.
As amostras usam os mesmos pares em ambas as quantizações, com igual número de casos por grupo.

O [avaliador](../tests/kimi_pt_br.c) exige que o texto codificado e decodificado seja idêntico byte a byte.
Cada opção deve ocupar um único token com espaço inicial. O modelo recebe apenas a entrada, sem histórico,
alternativas ou gabarito. No relatório `build/avaliacao-pt-br/resultado-q5.json` ou `resultado-q8.json`,
consulte os totais e o detalhamento por grupo.

- `preferiuCorreta` conta quantas vezes o modelo atribuiu pontuação maior à palavra esperada que à alternativa.
  Escolher sempre a mesma opção em cada grupo rende 50%. Os empates aparecem em `empates`.
- `gerouCorreta` conta quantas vezes o próximo token escolhido com temperatura zero entre todos os tokens
  permitidos coincidiu com a palavra esperada. Em continuações abertas, outras palavras também podem ser válidas.

Abra o arquivo de mesmo nome com extensão `.html` no navegador para consultar as previsões por grupo e filtrar erros e empates.
O arquivo `.jsonl` registra as previsões e as duas pontuações por caso.
Amostras recebem o sufixo `-400` ou `-2000`. Um relatório de baixa pontuação é um resultado válido.
Uma falha na leitura do texto, na tokenização ou na execução interrompe o teste.

## Qwen experimentais para uma CPU

Os três checkpoints abaixo estão disponíveis em Q8 no
[pré-release do fork](https://github.com/kaiquesilvatogo/smolmoe-c99/releases/tag/models-experimental-v1).
Cada `.smoe` inclui configuração e tokenizer. O 0,5B vem em um único arquivo e os dois 1,5B vêm em três partes,
com instruções para juntá-las nas notas do pré-release. Os pesos são distribuídos sob Apache-2.0.

| Arquivo | Uso | Pico de RAM |
|---|---|---:|
| `qwen2.5-0.5b-instruct-abliterated-v3-q8.smoe` | Chat geral. [Huihui AI](https://huggingface.co/huihui-ai/Qwen2.5-0.5B-Instruct-abliterated-v3/tree/3dee99dac7c99318ed2b4e9932bfbbac060fb024) | 549 MiB |
| `qwen2.5-1.5b-instruct-abliterated-q8.smoe` | Chat geral. [C4445654](https://huggingface.co/C4445654/abliterated-Qwen2.5-1.5B-full/tree/0a68a08185d69f4a973db9f0946272d2bac3b281) | 1.672 MiB |
| `qwen2.5-1.5b-slips-risk-q8.smoe` | Análise de causas e priorização de alertas do Slips IDS. [Stratosphere](https://huggingface.co/stratosphere/qwen2.5-1.5b-slips-immune-risk/tree/bbfa286565c0960e4f85029737c19d13dbae4e57) | 1.672 MiB |

Os picos são do processo de inferência na CLI em Linux ARM64 com uma CPU lógica, limite de 8 GB e contexto de 2.048
tokens. Os testes dos modelos de 1,5B geraram dois tokens por checkpoint. A paridade de qualidade e velocidade
com os modelos originais ainda precisa de medição.

Para abrir um modelo convertido na [interface desktop](DESKTOP.md), passe o caminho à GUI. No exemplo, o arquivo
está na raiz do checkout e o executável já foi compilado com `make gui`.

```sh
build/smolmoe-gui qwen2.5-0.5b-instruct-abliterated-v3-q8.smoe --threads 1 --context 2048
```

Também é possível abrir a GUI com `build/smolmoe-gui --threads 1 --context 2048` e arrastar o arquivo para a janela.

### Usar os atalhos no Windows

Depois de `make gui`, coloque cada arquivo da tabela anterior na pasta correspondente abaixo com o nome
`model.smoe`. Para um modelo dividido, junte as partes na ordem 00, 01 e 02 conforme a página do pré-release.
Compare o resultado de `Get-FileHash -Algorithm SHA256 CAMINHO` com o hash do arquivo completo listado neste guia.
Mantenha a licença junto aos pesos. Os atalhos usam uma thread e contexto de 2.048 tokens.

| Atalho na pasta `kit` | Pasta dentro de `models` |
|---|---|
| `Qwen-0.5B-Abliterado.cmd` | `qwen2.5-0.5b-instruct-abliterated-v3` |
| `Qwen-1.5B-Abliterado.cmd` | `qwen2.5-1.5b-instruct-abliterated` |
| `Qwen-1.5B-Slips.cmd` | `qwen2.5-1.5b-slips-risk` |

Na distribuição portátil, deixe os atalhos ao lado de `smolmoe-gui.exe` e da pasta `models`.
Os atalhos abrem o modelo diretamente. A [avaliação de 1.000 perguntas](AVALIACAO-QWEN-ABLITERADO.md)
se refere apenas ao Abliterated de 1,5B.

### Slips e consulta de protocolos

O [modelo da Stratosphere](https://huggingface.co/stratosphere/qwen2.5-1.5b-slips-immune-risk)
foi ajustado para duas consultas distintas sobre as evidências de um incidente do Slips IDS.
Peça a causa provável e a avaliação de risco em mensagens separadas. Preserve as relações entre os eventos,
o perfil de origem e a janela de tempo. Revise as conclusões com os registros originais.

Para consultar os [resumos de RFCs](RFCS.md) durante o chat, gere o catálogo com `make manuais-rfc`
e abra a janela a partir da raiz do projeto com o comando abaixo.

```sh
build/smolmoe-gui models/qwen2.5-1.5b-slips-risk/model.smoe --threads 1 --context 2048 --manuais manuais/rfc.smman
```

Na pasta portátil do Windows, substitua `build/smolmoe-gui` por `.\smolmoe-gui.exe`.
Use um termo indexado, como `RFC 1034`, para inserir um resumo na pergunta. Confira o aviso
`(manual: rfc-1034)`. A janela desliga as ferramentas de chat quando recebe um catálogo.
O atalho padrão do Slips não carrega um catálogo.

### Converter os checkpoints localmente

Escolha um dos pares de repositório e revisão abaixo. Com a CLI `hf` do Hugging Face e o Bun instalados, baixe os
três arquivos e gere o `.smoe` a partir da raiz do projeto.

| Repositório | Revisão |
|---|---|
| `huihui-ai/Qwen2.5-0.5B-Instruct-abliterated-v3` | `3dee99dac7c99318ed2b4e9932bfbbac060fb024` |
| `C4445654/abliterated-Qwen2.5-1.5B-full` | `0a68a08185d69f4a973db9f0946272d2bac3b281` |
| `stratosphere/qwen2.5-1.5b-slips-immune-risk` | `bbfa286565c0960e4f85029737c19d13dbae4e57` |

```sh
repo=huihui-ai/Qwen2.5-0.5B-Instruct-abliterated-v3
revisao=3dee99dac7c99318ed2b4e9932bfbbac060fb024
origem="downloads/${repo##*/}"
destino="build/modelos-experimentais/${repo##*/}"
hf download "$repo" config.json tokenizer.json model.safetensors --revision "$revisao" --local-dir "$origem"
```

Para o Slips, antes de converter, grave uma cópia da configuração e do tokenizer no formato que o importador
aceita. O RoPE continua com theta 1.000.000 e o vocabulário e os pesos são reaproveitados. O exemplo usa `jq`.

```sh
compat="$origem/smolmoe"
mkdir -p "$compat"
jq '.rope_theta = .rope_parameters.rope_theta | del(.rope_parameters)' "$origem/config.json" > "$compat/config.json"
jq '.decoder = {type: "ByteLevel", add_prefix_space: false, trim_offsets: false, use_regex: false}
    | .post_processor = null
    | .pre_tokenizer.pretokenizers[1].trim_offsets = false' "$origem/tokenizer.json" > "$compat/tokenizer.json"
ln "$origem/model.safetensors" "$compat/model.safetensors"
origem="$compat"
```

Converta e abra o arquivo gerado. Use um diretório de saída novo para cada conversão.

```sh
bun scripts/convert.ts qwen2-custom "$origem" "$destino" --container v3 --threads 1
bun scripts/convert.ts check "$destino/model.smoe"
build/smolmoe-gui "$destino/model.smoe" --threads 1 --context 2048
```

Os hashes SHA-256 dos arquivos Q8 aparecem na ordem da tabela.

```text
0f0c149be97caaa2d67c003296cbc64c0d5f789acd86be6c668d143bb46110d4
275d8568c235b6baa0ec7efe978878ab24df8ac4181a7351d09807539a697537
c1dadd654facd37e7a4a9f6cfea0605f6811b1d3ad48ff0b30a948b7501f9cdc
```

## Opção 1: baixar os pesos já convertidos

```sh
bun scripts/fetch-models.ts                 # todos os modelos (ou: make models)
bun scripts/fetch-models.ts tinystories-15m # só um
```

O script baixa os arquivos listados em `models/manifest.json` do Release `models-v1` do repositório e confere tamanho
e SHA-256 antes de colocar cada um no lugar. Um download corrompido ou interrompido nunca fica em `models/`. Arquivos
já presentes e verificados são pulados. O repositório é privado, então o script precisa de credencial: usa `GH_TOKEN`
ou `GITHUB_TOKEN` e, sem eles, o login do `gh` (`gh auth login`). Em um fork, aponte para o Release certo com
`SMOLMOE_MODELS_REPO=dono/nome`.

Para copiar à mão (de outra máquina, por exemplo), coloque `model.smoe` e o tokenizer no diretório do modelo e
confira os hashes:

| Arquivo | SHA-256 |
|---|---|
| `qwen2.5-0.5b-instruct/model.smoe` | `9f6de8916fcfe841245a0ae7593ba66b5d2cac98c4f8d13fa4ad696889055260` |
| `qwen2.5-0.5b-instruct/tokenizer.qbp` | `12512c1c37f89ca0e9341a19ee8cba3c23b81c33678fcdff9b8aa0720bc4edac` |
| `tinystories-15m/model.smoe` | `df99487f97b88103ca7e44703870ee5909fef71b663a3c2af25390d1d065a9dc` |
| `tinystories-15m/tokenizer.spb` | `9f439ef87c7bef9c873a70a89cb8f4386f4cec246b69d488b8f45cadca8988f2` |

```sh
sha256sum models/*/model.smoe models/*/tokenizer.*                      # Linux / Git Bash
Get-FileHash models\*\model.smoe -Algorithm SHA256                      # PowerShell
```

## Opção 2: converter a partir dos originais

O conversor é `scripts/convert.ts` (TypeScript/Bun) e roda em qualquer sistema, inclusive no Windows nativo. Os
comandos `fetch-*` usam revisões fixas e conferem SHA-256 dos arquivos declarados; para Gemma, isso cobre o checkpoint
1B usado pelo atalho `make gemma`. Conversões manuais gravam os hashes de entrada em `provenance.json`.

```sh
bun scripts/convert.ts fetch-qwen2 downloads/qwen2.5-0.5b-instruct-src
bun scripts/convert.ts qwen2 downloads/qwen2.5-0.5b-instruct-src models/qwen2.5-0.5b-instruct

bun scripts/convert.ts fetch-qwen2 downloads/qwen2.5-1.5b-instruct-src --size 1.5b   # 3,1 GB
bun scripts/convert.ts qwen2 downloads/qwen2.5-1.5b-instruct-src models/qwen2.5-1.5b-instruct

bun scripts/convert.ts fetch-gemma3 downloads/gemma-3-1b-it          # requer HF_TOKEN
bun scripts/convert.ts gemma3 downloads/gemma-3-1b-it models/gemma-3-1b-it

bun scripts/convert.ts fetch-phi3 downloads/phi-4-mini-instruct      # 7,7 GB
bun scripts/convert.ts phi3 downloads/phi-4-mini-instruct models/phi-4-mini-instruct

bun scripts/convert.ts fetch-llama downloads/dolphin3.0-llama3.2-1b  # 2,5 GB (ou: make dolphin-weights)
bun scripts/convert.ts llama downloads/dolphin3.0-llama3.2-1b models/dolphin3.0-llama3.2-1b

bun scripts/convert.ts fetch-deepseek downloads/deepseek-r1-distill-qwen-1.5b  # 3,6 GB (ou: make deepseek-weights)
bun scripts/convert.ts deepseek downloads/deepseek-r1-distill-qwen-1.5b models/deepseek-r1-distill-qwen-1.5b

bun scripts/convert.ts fetch-granite downloads/granite-3.1-1b-a400m-instruct  # 2,7 GB (ou: make granite-weights)
bun scripts/convert.ts granite downloads/granite-3.1-1b-a400m-instruct models/granite-3.1-1b-a400m-instruct
```

- **Granite 3.1 1B A400M Instruct:** GraniteMoe, com 32 experts por camada e 8 por token. O conversor separa os experts
  empacotados e embute nos pesos os quatro multiplicadores do modelo, então o motor não muda. A conversão leva uns 11 s
  e gera 1,5 GB: `model.smoe` tem SHA-256 `1aa29534a26a48c44eaa66505694b82e0d38b5414a443d6abc090a107e931889` e
  `tokenizer.qbp`, `bd19e6205889031bdfcf364dd6761c1503981ff336ab7468c39876eb28eaeda0`. Conferido contra uma
  referência em ponto flutuante e contra os ids do Hugging Face; números e nota em [DECISIONS.md](DECISIONS.md),
  iteração 17.

- **DeepSeek-R1-Distill-Qwen-1.5B:** a rede é a do Qwen2, com cabeça de saída própria (`lm_head.weight`, não
  ligada ao embedding) e `rope_theta` 10000. O vocabulário é o do Qwen, com os tokens especiais do DeepSeek. O
  tokenizer usa o template de chat próprio dele: `<｜begin▁of▁sentence｜>`, sistema, `<｜User｜>`, mensagem,
  `<｜Assistant｜><think>`. `<think>` e `</think>` ficam como tokens comuns, porque o modelo os escreve. Ele não tem
  ferramentas. A conversão leva cerca de 35 s e gera 2,0 GB: `model.smoe` tem SHA-256
  `a36a895b55dce65a55795f91c2662d10544ef4c1e9727961e56a14db6502010d` e `tokenizer.qbp`,
  `c4ba7118dff2c6c12034e5ec224a6941680b38d1a7a54e3be0d98efcd7d5180d`. Os logits são iguais com 1 ou 3 threads, com
  lotes de 1 ou 7 e nos kernels escalares (`tests/more-models.test.ts`). Ele não foi comparado com uma referência em
  float64, porque a referência só existe para Phi-3 e Qwen3-MoE. No nativo, escreve a 6 tok/s neste notebook.
  Na decodificação gulosa, erra fatos simples em português: diz que a capital do Brasil é Braga.
- **Mistral:** fica de fora por decisão de 2026-11-26. Só entram modelos que cabem no navegador, e o menor Mistral
  (Ministral 3 3B) tem 3,6 GB em Q8.

- **Llama 3.x:** `llama` converte qualquer checkpoint `LlamaForCausalLM` com o tokenizer do Llama 3 (Dolphin 3.0
  Llama 3.2 1B e 3B, Dolphin 3.0 Llama 3.1 8B, Llama 3.2 e 3.1 da Meta). Só o 1B tem `fetch-llama` com hashes fixos;
  para os outros, baixe o diretório do Hugging Face e rode `llama` nele: os hashes vão para `provenance.json`. A
  cabeça de saída separada do 8B é gravada à parte. O Q8 do 8B tem cerca de 8,5 GB e não cabe em 8 GB de RAM; use
  `smolmoe-quantize` para o Q5 (cerca de 5,5 GB). O cache KV é F32: no 8B são 128 KB por posição de contexto
  (`--context 4096` = 512 MB). Os modelos Instruct da Meta saem sem template de chat (só texto puro), porque o
  template nativo do Llama 3 ainda não foi implementado; os Dolphin usam ChatML e têm chat.
- **Dolphin 3.0 Llama 3.2 1B, medido** (i7 com AVX-512 VNNI, 4 threads, logits contra uma referência float32
  independente com a semântica do Hugging Face num trecho de 810 tokens): KL médio 0,0045 e top-1 igual em 96% das
  posições; perplexidade 21,79 (referência), 22,02 em Q8 (+1,1%) e 23,61 em Q5 (+8,4%). Tokenizer igual ao do
  Hugging Face em 411 de 412 textos; o caso diferente é `<|im_start|>` digitado pelo usuário, que o runtime trata
  como texto de propósito. Decode de cerca de 14 a 16 tok/s.

- **Qwen:** a saída é idêntica byte a byte aos arquivos do Release (os hashes da tabela acima). Leva cerca de 9 s.
- **Qwen2.5-1.5B:** candidato a modelo do kit de manutenção, ainda fora do Release. O conversor reconhece o tamanho
  pelo `config.json`. Leva cerca de 40 s e gera 1,7 GB. A saída é determinística: `model.smoe` tem SHA-256
  `790e20de4db9b9508817685e32608ddaf63e359d14550580d895f20521320214`, e o `tokenizer.qbp` é o mesmo do 0,5B. No
  mesmo texto em pt-BR, ele tem NLL de 1,99 contra 2,50 do 0,5B (`tests/convert-qwen.test.ts`, que roda com
  `SMOLMOE_QWEN15_SOURCE=downloads/qwen2.5-1.5b-instruct-src`).
- **Phi-4-mini:** leva cerca de 40 s com 8 threads e gera 4,3 GB. O Release não o hospeda, porque o GitHub limita
  cada arquivo a 2 GB. A saída é determinística: `model.smoe` tem SHA-256
  `83c24b62192add141c230cf30d92d5c0a14d0f36b4642b3249801277419d3468` e `tokenizer.qbp`,
  `773973f89c1882343167260c0ef227da4237ecf448d19b34ae3821843780d36f`.
- `--container v3` gera um arquivo único, com config e tokenizer embutidos. `bun scripts/convert.ts check MODELO`
  confere um modelo com as mesmas regras do carregador em C.

A conversão é com perda (Q8 com escala F32 por bloco de 32). Ela permuta as linhas de Q/K para o RoPE de pares
adjacentes e reordena os IDs dos tokens para a convenção do runtime. Os detalhes de cada modelo ficam na sua
`provenance.json`, e o formato está em [FORMAT.md](FORMAT.md).

O TinyStories ainda usa o conversor antigo em Python (`tools/import_llama2c.py`); a migração está no roadmap.

## Phi-4-mini-instruct (Microsoft, 3,8B)

```sh
build/smolmoe --model models/phi-4-mini-instruct/model.smoe --config models/phi-4-mini-instruct/config.ini \
  --tokenizer models/phi-4-mini-instruct/tokenizer.qbp
```

- **Contexto:** até 4096 tokens. É o limite em que o modelo não precisa da escala de contexto longo.
- **Memória:** cerca de 4,4 GB, quase todos pesos mapeados.
- **Velocidade neste notebook:** cerca de 4 tokens/s escrevendo e 12 tokens/s lendo.
- **Ferramentas:** o runtime reconhece o formato de chamada do tokenizer Phi e oferece as ferramentas nativas do chat (`data_atual`, `dias_ate`, `calcular`, `converter`, `contar`).

## Variante Q5 (menos memória)

```sh
build/smolmoe-quantize --in models/qwen2.5-0.5b-instruct/model.smoe --out models/qwen2.5-0.5b-instruct/model-q5.smoe
```

Use `--model .../model-q5.smoe` com a mesma `config.ini` e o mesmo tokenizer. Custos e ganhos medidos estão em
[DECISIONS.md](DECISIONS.md) (iteração 2).

## Licenças

- Qwen2.5-0.5B-Instruct: Apache-2.0 (`models/qwen2.5-0.5b-instruct/LICENSE-Qwen.txt`).
- Gemma 3 1B Instruct: [Gemma Terms of Use](https://ai.google.dev/gemma/terms/); o acesso ao checkpoint no Hugging
  Face exige aceitar os termos. Antes de redistribuir pesos ou executáveis empacotados com Gemma, siga as condições
  de distribuição dos termos oficiais.
- Phi-4-mini-instruct: MIT (`models/phi-4-mini-instruct/LICENSE-Phi.txt`).
- Dolphin 3.0 Llama 3.2 1B: [Llama 3.2 Community License](https://www.llama.com/llama3_2/license/) (derivado do
  Meta Llama 3.2). Redistribuir pesos ou executáveis empacotados exige seguir a licença: incluir uma cópia dela,
  manter o aviso "Built with Llama" e respeitar a política de uso aceitável da Meta.
- DeepSeek-R1-Distill-Qwen-1.5B: MIT (`models/deepseek-r1-distill-qwen-1.5b/LICENSE-DeepSeek.txt`), derivado do
  Qwen2.5-Math-1.5B (Apache-2.0).
- Granite 3.1 1B A400M Instruct: Apache-2.0, segundo a página do modelo (o repositório da IBM não traz o texto da
  licença).
- TinyStories 15M e o tokenizer do llama2.c: MIT (`licenses/llama2.c-MIT.txt`).

Ver também [THIRD_PARTY.md](../THIRD_PARTY.md).
