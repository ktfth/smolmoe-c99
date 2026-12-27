# WebAssembly

Converse pelo navegador com o smolmoe, carregue modelos locais e aprenda a compilar e servir a aplicação web.

A página `web/` roda o chat inteiro no navegador de quem a abre, em WebAssembly. O servidor só entrega arquivos
estáticos (a página, o `.wasm` de 300 KB e os pesos), e nenhuma mensagem sai do computador. É o mesmo código C do
binário nativo e o mesmo motor de conversa (`src/engine.c`). Com o Qwen, ela usa as cinco ferramentas locais:
`data_atual`, `dias_ate`, `calcular`, `converter` e `contar`.

**Publicada em <https://smolmoe.aldeia-viva.com.br>** (2026-11-26, Vercel; versão 0.6.0 desde 2026-12-22). Os pesos ficam no Hugging Face, em
[ktfth/smolmoe-web](https://huggingface.co/ktfth/smolmoe-web). `make run-web` roda a mesma página no seu computador.
Os outros jeitos de rodar estão em [CAMINHOS.md](https://smolmoe-c99.aldeia-viva.com.br/execucao/).

## Usar

1. Abra a página no Chrome ou no Edge recentes (testada no Chrome). O Firefox e o Safari também têm WebAssembly SIMD
   e threads, mas ainda não foram testados.
2. Escolha uma das opções:
   - **Baixar e abrir:** os modelos com URL no `models.json`. São dois: o Qwen 2.5 0.5B (560 MB) e o
     DeepSeek-R1-Distill-Qwen-1.5B (2,0 GB). Depois que o modelo abre, uma cópia fica no cache do navegador, e só a
     primeira visita baixa. Uma cópia de tamanho errado, ou que o motor recusa, nunca fica no cache. A chave leva o
     SHA-256 do modelo, então uma versão nova é baixada de novo.
   - **Abrir arquivos:** um `.smoe` autocontido (o do Release, ou um gerado com `--container v3`), ou o `model.smoe`
     junto com o `config.ini` e o `tokenizer.qbp` da mesma pasta.
   - **Abrir pasta do modelo:** a pasta que o conversor gera, como `models/qwen2.5-0.5b-instruct`. A página escolhe
     o `model.smoe` (não o `model-q5.smoe`), o `config.ini` e o `tokenizer.qbp`, e ignora o resto.
   - **SHA-256:** o download e a cópia do cache são conferidos contra o `sha256` do `models.json` enquanto são copiados
     para a memória do módulo (`web/sha256.ts`), antes de abrir o modelo e antes de guardá-lo. Uma cópia do cache que
     não confere é apagada. Uma entrada com URL e sem `sha256` não é baixada nem lida do cache: só abre como arquivo.
     Os arquivos que você escolhe não são comparados com o catálogo; valem só as conferências do motor. O hash custa
     CPU no worker: ~130 MB/s medidos no Bun num Mac (~4 s para os 560 MB do Q8); no navegador não foi medido.
3. **Abertura:** a página mostra o progresso da preparação em tokens do prompt do sistema. O prompt processado (o
   cache KV) é guardado no navegador e também publicado junto dos pesos. Na prática, nem a primeira visita processa
   o prompt.
4. **Parar** interrompe a resposta no próximo token. Com o DeepSeek no navegador, um token pode levar alguns
   segundos, então a parada também leva. Enquanto o modelo ainda lê a pergunta, ela só acontece no primeiro token.
   Uma resposta que estava no meio de uma chamada de ferramenta sai inteira da conversa.

O DeepSeek pensa antes de responder. O raciocínio aparece num bloco acima da resposta: "Pensando… (N tokens)"
enquanto ele escreve, recolhido quando a resposta chega. Se o limite de tokens ou o Parar acabam com a resposta antes
do `</think>`, o bloco diz que o modelo parou sem responder. O botão Copiar copia só a resposta.

As perguntas de manutenção que o livro de receitas conhece ("como ver a memória livre no PowerShell") recebem o
comando pronto, sem passar pelo modelo. Um aviso antes dele diz isso ("receita pronta para ver..."). Com o DeepSeek,
antes desse aviso, a página tomava o comando por raciocínio e mostrava "Pensando…" para sempre. Ele não usa ferramentas e é fraco em fatos em português. Na decodificação gulosa, por exemplo,
diz que a capital do Brasil é Braga, igual no nativo. As respostas dele vão até 1024 tokens, e as do Qwen até 512.

O `!comando` não existe na página: o navegador não tem shell.

## Construir e testar localmente

```sh
make run-web                         # compila e inicia a página em localhost:8080
make ZIG=/caminho/do/zig web        # build/web: index.html, app.js, workers, smolmoe.wasm, vercel.json
bun scripts/serve-web.ts            # http://localhost:8080/, com os cabeçalhos COOP/COEP
```

O build precisa do zig 0.13, que traz a libc do WASI, e do bun. O servidor local oferece os `.smoe` que estiverem em
`build/web` e manda os arquivos de 1 GB ou mais em pedaços: o `Bun.serve` trava com um arquivo de 2 GB inteiro no
Windows. Os testes `tests/wasm.test.ts` e `tests/web.test.ts` rodam com `make test` quando `build/wasi` e `build/web`
existem. No CI, eles são obrigatórios (`SM_EXPECT_WASM=1`).

## Publicar

- **Página:** copie `index.html`, `app.js`, `engine-worker.js`, `pool-worker.js`, `smolmoe.wasm`, `vercel.json` e
  `models.json` de `build/web` para `build/vercel-web`, a pasta ligada ao projeto `smolmoe-aldeia-viva-com-br`. Depois,
  `vercel deploy --prod --yes` nessa pasta. O `vercel.json` envia `Cross-Origin-Opener-Policy: same-origin` e
  `Cross-Origin-Embedder-Policy: require-corp`. Sem eles, o navegador não libera memória compartilhada, e a página
  avisa disso. O `.vercelignore` deixa de fora `.env*`, `.vercel` e `*.smoe`. O `vercel link` cria um `.env.local`
  com um token: apague-o.
- **Pesos:** `build/hf` tem os dois `.smoe` autocontidos, as licenças (Apache-2.0 no Qwen, MIT no DeepSeek), um
  README e a pasta `prompts/`. Ela vai para o Hugging Face com a biblioteca `@huggingface/hub` e o `HF_TOKEN` do
  `.env`. O `models.json` aponta os pesos para um commit fixo e os prompts para `main`.
  - O Hugging Face manda CORS no redirecionamento e no CDN, então o download funciona com COEP.
  - Os tamanhos e os SHA-256 do `models.json` precisam ser os dos arquivos publicados.
- **Prompts publicados:** o nativo grava o prompt do sistema processado com a mesma chave e os mesmos bytes que a
  página. Por isso, um arquivo gerado no nativo vale no navegador. Para gerar:

  ```sh
  printf '/sair\n' | SMOLMOE_KV_CACHE=build/hf/prompts build/smolmoe --model build/web/MODELO.smoe -i --no-book --context 2048
  ```

  A chave muda com o modelo, o prompt, as ferramentas e a versão do smolmoe. Depois de uma mudança assim, gere e
  publique os prompts de novo. Sem o arquivo da chave nova, a página só processa o prompt ela mesma.

## Como funciona

| Peça | Arquivo | Papel |
|---|---|---|
| Motor | `src/engine.c` | Uma conversa: ferramentas, rollback de chamadas, limites de contexto, prompt do sistema guardado. É o mesmo do terminal. |
| Entrada do navegador | `src/web.c` | `sm_open` (modelo, config e tokenizer à parte), `sm_kv_key`, `sm_start`, `sm_kv_export`, `sm_send`, `sm_traits`; saída e progresso por funções importadas. |
| Host | `web/wasm-host.ts` | Memória compartilhada de 4 GiB (2 GiB se o navegador não reservar mais), threads, chamadas WASI, a flag de parar. |
| Worker do motor | `web/engine-worker.ts` | Põe os pesos direto na memória do módulo, abre o modelo, prepara ou carrega o prompt e responde à página. |
| Origem dos pesos | `web/model-source.ts` | Cache ou download, conferidos pelo SHA-256 do catálogo; o cache só recebe um modelo que conferiu e abriu. Prompts guardados e publicados. |
| Identidade do arquivo | `web/checkpoint-id.ts` | SHA-256 dos SHA-256 de blocos de 8 MiB, calculado na leitura com o SHA-256 do navegador. |
| Arquivos abertos | `web/model-files.ts` | Escolhe o `.smoe`, o `config.ini` e o `tokenizer.qbp` numa seleção ou pasta. |
| Raciocínio | `web/thinking.ts` | Separa o raciocínio da resposta num modelo que pensa (`</think>`) e dá o título do bloco. |
| Threads | `web/pool-worker.ts` | Uma instância do módulo por thread, na mesma memória, cada uma com a sua pilha. |
| Página | `web/app.ts`, `web/index.html` | Só a interface. O texto do modelo entra sempre como texto, nunca como HTML. |

- **Threads sem Emscripten.** O plano previa o Emscripten, mas instalá-lo nesta máquina foi bloqueado. O zig já estava
  instalado e compila para WASI, só que sem pthreads. O pool não precisa deles:
  - o host cria as instâncias de trabalho antes do `main`;
  - cada uma ocupa uma vaga do pool e dorme em `memory.atomic.wait` até haver trabalho.
  - A vantagem: o módulo testado no CI é o mesmo que o navegador roda, compilado pelo mesmo compilador.
- **Kernels SIMD128.** Seguem a estrutura dos kernels NEON e a ordem de lanes do código escalar. O "relaxed SIMD" fica
  de fora, porque os resultados dele variam de máquina para máquina.
- **Determinismo.** Os testes provam que o WebAssembly dá exatamente os números do binário nativo:
  - o hash dos logits do TinyStories e do Qwen (Q8 e Q5), com 1, 2 e 4 threads, é o mesmo do nativo;
  - um chat com ferramenta sai idêntico ao do nativo, byte a byte;
  - o prompt do sistema processado no Chrome tem os mesmos bytes do processado no nativo (SHA-256 conferido).
- **Prompt do sistema guardado.** A chave (`engine_system_kv_key`) cobre o modelo, o prompt, a versão e o formato do
  cache. O modelo entra pela identidade do arquivo (`engine_checkpoint_id`), não pelos bytes inteiros. Calcular o
  SHA-256 de 560 MB dentro do WebAssembly levava 30 s; o SHA-256 do navegador, durante a leitura, leva poucos segundos.
  Na volta ao site, a identidade vem guardada junto do modelo no cache. Uma cópia guardada que não confere com o
  conteúdo é recusada, e o motor processa o prompt de novo.
- **Parar.** O worker fica ocupado enquanto escreve, então a página não consegue mandar mensagem para ele. Por isso,
  ela marca uma flag numa memória compartilhada (`Atomics`), que o motor consulta antes de cada token (`sink.stop`).

## Velocidade (notebook i7-10610U, 2026-11-26)

| Abertura no Chrome | Qwen 0.5B Q8 | DeepSeek 1.5B Q8 |
|---|---|---|
| Primeira visita (download do Hugging Face e prompt publicado) | 35,7 s (560 MB) | 112,5 s (2,0 GB) |
| Volta ao site (cache do navegador) | 2,3 s | não medido |
| Antes destas mudanças (prompt processado a cada abertura, sem progresso) | 128 a 148 s (709 tokens) | não abria (limite de 1,5 GB) |

| Escrita | Nativo, AVX2, 4 threads | Chrome, SIMD128, 4 threads |
|---|---|---|
| Qwen 0.5B Q8 | 5,4 tok/s | 3,7 tok/s |
| DeepSeek 1.5B Q8 | 6,1 tok/s | 0,6 tok/s |

- **Versão 0.6.0 no Chrome (2026-12-22).** As tabelas acima são de antes do SIMD no produto de matrizes. No site publicado,
  com a mesma pergunta (um texto curto repetido cinco vezes, resposta igual) e o Qwen 0.5B Q8, o tempo até o fim da resposta foi:
  - antes: 81, 90 e 111 s (mediana de 90 s);
  - 0.6.0: 19, 21, 22, 23, 30, 41, 76 e 107 s (mediana de 26 s).
  - O notebook estava perto de 100% de CPU com outros programas, e as versões foram medidas em sequência, não alternadas.
    Os tempos de 76 e 107 s são provavelmente dessa carga; a causa não foi isolada.
  - O DeepSeek respondeu "Quanto é 2+2?" em 23 s, a 7,2 tok/s (uma medição). A abertura pelo cache do navegador levou 133 s.
- **Máquina carregada.** Os números de 2026-11-07 eram 27 tok/s no nativo e 11 tok/s no Chrome. Nesta medição, o
  nativo caiu na mesma proporção, e o Docker, o WSL e o antivírus usavam de 30% a 40% da CPU.
- **DeepSeek no navegador, antes da 0.6.0:** a resposta a "Quanto é 2+2?", com raciocínio, levou quase 2 minutos. Uma de 240
  tokens leva de 4 a 6 minutos neste notebook. No WebAssembly, ele fica bem mais lento que o Qwen, além da diferença
  de tamanho; a causa ainda não foi investigada.
- **Q8 contra Q5:** no WebAssembly, o Q8 escreve 1,6× mais rápido que o Q5 (6,3 contra 4,0 tok/s numa thread). Por
  isso a página oferece o Q8.

## Limites atuais

- **Memória:** o módulo vai até 4 GiB menos uma página. O zig 0.13 lê `--max-memory` em hexadecimal (`FFFF0000`); o
  zig 0.14 do Gentoo lê em decimal. Cabem modelos de até ~3,5 GB, mas acima de 1 GB a resposta fica lenta. O
  Phi-4-mini (4,3 GB) não cabe, e nenhum Mistral cabe: o menor tem 3,6 GB em Q8.
- **Testes manuais:** no Chrome, foram testados o download do Hugging Face, o cache, o prompt publicado, as
  ferramentas, o Parar e o DeepSeek de 2 GB. Ainda faltam o Firefox, o Safari e a largura de celular, conferida só
  pelo CSS.
- **Thread travada:** se uma thread do pool falhar depois de começar, o motor fica esperando por ela, e é preciso
  recarregar a página.
- **Prompts velhos no navegador:** cada versão do smolmoe guarda um prompt novo (17 MB no Qwen, 4 MB no DeepSeek), e
  os antigos não são apagados.

[Documentação](https://smolmoe-c99.aldeia-viva.com.br/webassembly/) · [Fonte](https://github.com/ktfth/smolmoe-c99/blob/11f25e47e7d0b19dadd5e428c993ff56af73a6d7/docs/WEB.md)
