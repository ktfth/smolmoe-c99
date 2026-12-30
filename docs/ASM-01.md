# ASM-01 — produtos escalares Q5 e Q8 em Linux x86-64

Experimento opt-in sobre `0f05d399e7a12617a008efd46dd6cd5015d206c9`. [Amostras, hashes e dispersão](resultados/asm01.json). Os pesos continuam no [formato existente](FORMAT.md). O checkout não continha o kit `dot.S`/`check.c`.

## Seleção e alcance

`make ASM_DOT=1` produz `build/asm/smolmoe`. Sem opção na CLI, `kernels_select` continua escolhendo o melhor backend conhecido. `--asm-dot` seleciona os dois dots simples e `--asm-dot2` troca o Q5 pelo laço de dois blocos. Para desligar, omita a opção. O build normal e o alvo `scalar` dispensam o objeto ELF. Use diretórios BUILD distintos ao mudar flags.

O campo JSON `backend` continua identificando o backend geral. `asm_dot` registra a seleção **para uma ativação** ou a razão do fallback. `--scalar` e `--fast` prevalecem em qualquer ordem. `kernels_try_asm` reutiliza a verificação de AVX2 com suporte do SO a YMM e a verificação de F16C de `compat.h`. Sem AVX2, mantém o dispatcher. Sem F16C, só substitui Q8. O próprio backend AVX2 anterior exige F16C. Q8 ASM é independente dele.

Na CLI, `src/main.c` passa por `run_prompt`, `prefill_prompt` e `model_forward`. Em `src/model.c`, as projeções e `output_logits` chegam a `matmul → mat_task → mat_rows`. O caminho normal chama `gemm_q8` ou `gemm_q5`. Em `src/kernels_x86.c` e `.inc`, `SM_G8/SM_G5` usam helpers privados de quatro linhas com um token e tiles ou quatro ativações em lotes, mais caudas privadas. Mudar apenas os ponteiros globais `dot_q8/dot_q5` não atingiria o modelo.

A seleção experimental percorre as linhas em `mat_rows` quando `ntok == 1` e o ponteiro do formato é ASM. Mantém a divisão entre threads, os vieses e a validação de finitude. Lotes maiores continuam no GEMM anterior. O custo de trocar o processamento de quatro linhas por chamadas individuais está incluído no A/B real. Não há GEMM novo.

## Contrato numérico

- `src/modelfile.c` verifica as escalas dos tensores. `src/kernels.h` define `DotQ8(w, xd, xq, nb)`. Na ABI System V LP64, os argumentos chegam em RDI, RSI, RDX e ECX. O retorno é XMM0. As ativações de `quantize_q8` têm escala FP32 e valores int8 em vetores separados, com passos 4 e 32. A cauda já vem zerada até completar o bloco. Zero blocos retorna +0 sem acessar os três vetores.
- Q8 usa FP32 e 32 bytes assinados. O escritor limita a magnitude a 127, mas o leitor aceita −128. `vpabsb` dá 0x80 para esse peso, lido como 128 sem sinal. `vpsignb` aplica o sinal à ativação em [−127,127]. Cada par de `vpmaddubsw` está em [−32512,32512], pois 2 × 128 × 127 = 32512. Para Q5, o limite é 4064. Não há saturação. `vpmaddwd` com uns soma os pares adjacentes e o máximo absoluto 65024 cabe exatamente em FP32.
- Q5 lê 2 bytes FP16 com sinal, 4 de máscara e 16 de nibbles nos offsets 0, 2 e 6. `vcvtph2ps` expande as escalas finitas exatamente. Os dwords da metade superior da cópia dos nibbles são deslocados quatro bits, seguidos de máscara 15 nas duas metades. O bit j da máscara seleciona 0xf0 se ausente ou 0 se presente. O OR com o nibble dá o byte assinado q−16, consumido em registradores. Sem repack nem leituras especulativas de um bloco seguinte no código.
- `dot_q8_scalar`, `dot_q5_scalar`, `accumulate_block` e `reduce8` de `src/kernels.c` são o oráculo. Cada lane recebe quatro produtos consecutivos. Dois `vmulps` separados calculam primeiro o produto das escalas e depois sua multiplicação pela soma inteira convertida. Um único acumulador, inclusive no laço duplo, soma em ordem crescente. Redução `((l0+l4)+(l2+l6))+((l1+l5)+(l3+l7))`. O código preserva o modo FP, sem FMA nem reassociação. Não toca a pilha ou registradores não voláteis e termina com `vzeroupper`. `readelf` confirmou GNU_STACK RW.
- Em GCC 16, o `objdump` de `dot_q5_avx2` mostra reserva de 0x240 bytes na pilha, chamada a `q5_scales` e produtos de escalas temporários em grupos de até 64 blocos. Isso motivou medir o laço direto e o desenrolado. `dot_q8_avx2` já usa a sequência de produtos inteiros e multiplicações separadas.

## Reprodução

Execute em Linux x86-64 ELF com GCC ou Clang, Make, Python 3 e Bun para a suíte geral. Use cópias locais de Qwen2.5-0.5B-Instruct com `config.ini` e `tokenizer.qbp` junto aos pesos. Para criar o Q5 em diretório novo, mantenha os originais intactos.

```sh
make -j3 test
make bench-kernels
make ASM_DOT=1 -j3 all test-unit test-asm
make ASM_DOT=1 BUILD=build/check CFLAGS=-DSM_DOT_TEST -j3 build/check/smolmoe test-asm ASM_ARGS=--long
make ASM_DOT=1 BUILD=build/san CC=clang OPT="-O1 -g -fno-omit-frame-pointer" \
  CFLAGS="-DSM_DOT_TEST -fsanitize=address,undefined -fno-sanitize-recover=all -Wno-error=c11-extensions" \
  LDFLAGS="-fsanitize=address,undefined" -j3 test-asm ASM_ARGS=--long
objdump -d -Mintel --disassemble=dot_q5_avx2 build/asm/obj/kernels.o
objdump -d -Mintel build/asm/obj/dot_x86_64.o
readelf -lW build/asm/smolmoe | grep GNU_STACK

m=models/qwen2.5-0.5b-instruct
q=$(mktemp -d)
cp "$m/config.ini" "$m/tokenizer.qbp" "$q/"
build/asm/smolmoe-quantize --in "$m/model.smoe" --out "$q/model.smoe"
for dir in "$m" "$q"; do
  taskset -c 2 make bench BENCH_ARGS="--model-dir $dir --scenario chat --threads 1 --batch 32 --context 2048 --tokens 8 --runs 1"
done
export SMOLMOE_KV_CACHE=0
python3 scripts/asm01.py validate "$m/model.smoe" "$q/model.smoe" build/validation.json
(ulimit -v 8388608; taskset -c 2 python3 scripts/asm01.py measure "$m/model.smoe" "$q/model.smoe" build/measured.json)
```

## Verificação

`tests/test_asm.c` compara bits para escalar, SIMD despachado e ASM, com seed 0x51a801. Em divergência, informa o primeiro prefixo divergente e seus bytes. Há páginas PROT_NONE após cada entrada, deslocamentos de bytes e escalas alinhadas a 4, 0/1/31/32/33/63/64/65 blocos e colunas, extremos, sinais, zeros, subnormais, quatro arredondamentos e cada quinto bit. A variante instrumentada mascara AVX2 e F16C separadamente. ASan/UBSan cobrem o C. As páginas de guarda cobrem os acessos do Assembly.

`scripts/asm01.py validate` compara byte a byte as linhas de `--trace` (%a, inclusive sinal de zero), separando os formatos. O oráculo real é o SIMD padrão com 1 thread e lote 1. Cada formato teve um único trace idêntico nas combinações de 1/2/4 threads e lote 1/32, contexto 2048, temperatura 0, seed 1, sem prefix cache. Foram 30 execuções com 5 tokens de prompt e 4 forwards de decode, 151936 logits por posição. Nenhuma divergência. Os modos 0/1/2 no JSON correspondem ao padrão, simples e duplo.

Somente `SM_DOT_TEST` conta [linhas Q8 ASM, linhas Q5 ASM, chamadas GEMM]. Com uma thread e lote 32, o trace calcula todos os logits de uma vez e o prefill registra [0,0,169]. No fluxo normal há 168 chamadas GEMM e 151936 dots da cabeça final. Com lote 1, o trace registra 2280320 dots no prefill. Cada forward de decode executa 456064 dots do formato selecionado. A medição usa binário sem contadores.

## Medição em uma CPU lógica

Intel Core i7-10610U no Arch Linux sob WSL2 6.18.58.1, seis CPUs lógicas expostas, L1d de 32 KiB por núcleo e L3 de 8 MiB. Sem VNNI. GCC 16.2.1, `-O3 -ffp-contract=off -fno-fast-math`, sem ISA global. A VM expunha 11,7 GiB e não impunha limite de cgroup. No A/B usei CPU 2, uma thread, limite de espaço virtual de 8 GiB por processo e orçamento do motor de 8 GiB. As validações multithread não entram nos tempos.

O `make bench` anterior às mudanças rodou o cenário chat com perfil, 131 tokens de entrada e 8 gerados, em paralelo à suíte. Q5 registrou 10,1 tok/s de prefill e 5,9 de decode, Q8 registrou 25,8 e 10,7. São sondagens iniciais. A comparação abaixo usa o mesmo binário com e sem a opção, após a suíte, duas séries de nove pares por caso. Em cada série descartei um par de aquecimento e alternei a ordem, começando por ASM no primeiro par medido. Repeti a série por causa da variação do TTFT. Nenhuma amostra medida foi removida.

O microbenchmark reaproveita uma ativação para linhas de 32 blocos e compara cada função com o dot AVX2 despachado. O conjunto pequeno usa 16 linhas (11 KiB de pesos Q5 ou 18 KiB Q8) e 8192 passagens. O grande usa 32768 linhas (22 ou 36 MiB) e quatro passagens. Cada amostra verifica o checksum dos bits. Ciclos de usuário vêm de `perf_event_open`, sem o executável perf. O teste do modelo usa o prompt cru “A capital do Brasil é”, 12 tokens gerados, lote 32, 11 forwards de decode e SHA-256 dos bytes de saída. TTFT inclui a carga. O estado do cache de páginas do SO é desconhecido.

As tabelas mostram medianas das 18 observações por lado, na ordem AVX2 → ASM. A variação percentual é a mediana das variações **dentro de cada par**, que pode até ter sinal diferente da razão entre as duas medianas. A dispersão ao lado é o desvio absoluto mediano (MAD) em pontos percentuais. O JSON inclui os MADs absolutos, os dois grupos de nove e cada amostra.

| Dot | Pesos | ns/bloco | ciclos/bloco | Δ tempo pareado ± MAD |
|---|---|---:|---:|---:|
| Q5 simples | L1 | 4,45 → 3,55 | 11,09 → 9,17 | −11,56% ± 7,05 |
| Q5 simples | > L3 | 4,87 → 4,17 | 14,38 → 12,17 | −15,63% ± 3,65 |
| Q5 duplo | L1 | 3,68 → 3,10 | 10,78 → 8,78 | −14,58% ± 3,49 |
| Q5 duplo | > L3 | 4,83 → 4,13 | 14,39 → 11,81 | −14,53% ± 2,60 |
| Q8 | L1 | 2,63 → 2,78 | 6,14 → 6,19 | +0,02% ± 9,79 |
| Q8 | > L3 | 4,90 → 4,76 | 11,85 → 11,60 | −0,42% ± 9,30 |

| Qwen2.5-0.5B | TTFT (ms) | Prefill (tok/s) | Decode (tok/s) | Δ decode pareado ± MAD | Maior RSS (MiB) |
|---|---:|---:|---:|---:|---:|
| Q5 simples | 223 → 252 | 31,83 → 29,77 | 13,64 → 15,97 | +26,19% ± 12,52 | 336,29 → 336,31 |
| Q5 duplo | 213 → 209 | 33,43 → 34,81 | 14,33 → 19,33 | +32,77% ± 4,90 | 336,32 → 336,32 |
| Q8 | 174 → 163 | 43,08 → 46,85 | 19,25 → 20,90 | +13,82% ± 9,08 | 542,39 → 542,47 |

## Decisão

**Q5 duplo é o candidato para uma promoção futura nesta CPU.** Superou 10% de redução de tempo por bloco nas duas séries e nos dois tamanhos, acima do MAD. A melhoria de decode foi +31,72% e +39,38%. No TTFT, +0,13% e +2,36% de tempo, sem regressão acima de 2% nas duas séries. Prefill variou +0,19% e −0,87% em tok/s. A variação pareada de RSS ficou abaixo de 0,02% em módulo. A conversão direta e a redução do trabalho de controle por bloco são hipóteses para o ganho. O decode compara também estratégias de percorrer linhas diferentes.

**Q5 simples fica como referência experimental.** A piora de 18,98% no TTFT na primeira série não se repetiu (−1,49% na segunda). O duplo teve menor dispersão no decode e em L1. Cada um foi pareado com seu próprio AVX2. Não houve campanha direta simples × duplo.

**Q8 permanece controle.** O decode melhorou 17,38% e 4,03% entre as séries, mas o ganho do dot isolado ficou dentro do ruído. O AVX2 já tem um laço curto e não precisa desempacotar Q5. A mudança de acesso às linhas pode afetar a banda. Nenhum ganho do GEMM em lotes foi demonstrado.

Escopo da evidência: uma VM, um prompt curto e um modelo denso. A afinidade da vCPU não fixa frequência nem o escalonamento físico no host. Não houve medição multithread, hardware sem AVX2/F16C, VNNI ou outra microarquitetura. O ganho medido não muda a seleção padrão.

## Estado da suíte

O primeiro `make test` encontrou Bun ausente no WSL2. A repetição com Bun 1.2.15 em diretório temporário passou nos testes C e em 874 testes Bun, com 99 ignorados e zero falhas. Após a alteração o build sem ASM, em cópia sem pesos, passou nos testes C e em 804 testes Bun, 169 ignorados e zero falhas. O build ASM passou no `test-unit`, no teste rápido, no longo com GCC e no longo com Clang 23, ASan e UBSan (1000026 blocos aleatórios Q8, 1000040 Q5, além dos casos dirigidos). A CLI confirmou fallback para scalar, fast e binário sem ASM. A matriz de logits com pesos reais foi executada separadamente no build instrumentado. A suíte Bun inteira com pesos não foi repetida após a mudança.

## Bateria adicional de 500 testes

[Relatório dos 500 pares](resultados/asm01-500.json). Esta bateria compara AVX2 e Assembly por formato. Os 25 prompts são diferentes dos usados nos [100 pares anteriores](resultados/asm01-100.json). Há 200 casos Q8, 100 Q5 simples e 200 Q5 duplos. A opção `--asm-dot2` também foi testada em Q8, onde deve continuar a chamar o mesmo dot. O script cruza 1 a 4 threads, lotes 1, 2, 3, 4 e 32 e caches KV em FP32 e FP16. Cada par mantém o mesmo tipo de KV nos dois lados. O cache de prefixo fica desligado.

O campo `id` identifica o caso. `base` e `asm` registram hashes e contadores. O teste compara os bytes dos traces completos e da saída antes de guardar os hashes. Usa prompt sem template, temperatura zero, seed 1, contexto 2048 e até três tokens gerados. Dois pares podem executar ao mesmo tempo. A duração da bateria serve apenas para dimensionar o teste.

Os **500 pares passaram**, com 2460 posições e 373762560 logits idênticos em 530,68 s. Dos 92 casos de lote maior que 1 com resto de um token, 76 executaram GEMM e ASM no mesmo prefill. Nos outros 16, todo o prompt tinha apenas um token. Cada lote apareceu 100 vezes e cada número de threads, 125 vezes. Houve 250 pares por precisão do cache KV.

### Correções

1. A redução de oito lanes podia levantar duas exceções em operações cujos resultados eram descartados. Depois de combinar as metades, `vmovhlps` formava [s2, s3, s2, s3]. A soma vetorial calculava s2+s2 e s3+s3 nas duas últimas posições. Uma entrada com apenas s2 = 2¹²⁷ devolvia o valor certo, mas o MXCSR registrava 0x28 (overflow e inexatidão). O teste anterior verificava os bits de controle e ignorava esses indicadores. A troca de pares com máscara 0x4e repete as somas necessárias, preserva a ordem das duas primeiras lanes e evita o overflow indevido. A correção alcança o Assembly e os dois helpers x86 em C, incluindo o GEMM. O teste dirigido em `tests/test_asm.c` exige resultado exato e indicadores limpos.
2. Com todos os logits solicitados, a última chamada do prefill pode ter um só token mesmo com `batch > 1`. O validador agora considera também `prompt_tokens % batch == 1`. A bateria confere o número de linhas ASM por fase para este Qwen, inclusive em caudas, e distingue as chamadas GEMM.

Os 500 pares usaram o Assembly corrigido contra o AVX2 original, congelado em um binário de teste. Em build separado, a matriz de 30 execuções com ambos corrigidos reproduziu os traces, as saídas e os contadores anteriores. Os testes dirigidos também passaram com GCC e Clang com ASan/UBSan. Em 24 execuções adicionais do binário sem contadores, a ordem das opções ASM manteve a saída e o backend de cada combinação com `--fast` e `--scalar`. As medições de desempenho acima pertencem à versão anterior à correção da redução.

Para repetir no código atual com Python 3.11 ou superior, use os caminhos de modelos da seção de reprodução. O script é específico do Qwen2.5-0.5B puro Q8 ou Q5, com 151936 logits por posição e 456064 linhas por forward unitário, em máquina com backend AVX2 e F16C.

```sh
make ASM_DOT=1 BUILD=build/check CFLAGS=-DSM_DOT_TEST -j3 build/check/smolmoe test-asm ASM_ARGS=--long
(ulimit -v 8388608; python3 scripts/asm01-500.py build/check/smolmoe "$m/model.smoe" "$q/model.smoe" build/asm01-500.json)
```
