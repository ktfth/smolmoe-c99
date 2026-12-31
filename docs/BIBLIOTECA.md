# Biblioteca local do SmolMoE

No Windows, extraia a pasta inteira do pacote e abra `kimi-k3-0.40b-q5-gui.exe`.
Clique em **Abrir manuais**. O programa funciona offline. A primeira tela oferece duas formas de pesquisa.

- **Consulta** procura um verbete no catálogo rápido. Digite `git status` para ver a finalidade de cada exemplo e copiar só o comando. Nada é executado. **Recentes** recupera consultas desta sessão.
- **Biblioteca** filtra os títulos enquanto você digita. Para ler o conteúdo de todos os volumes, digite uma expressão como `Promise.all` e clique em **Buscar nos textos**. Essa busca percorre uma obra por vez em segundo plano. Selecione o resultado para ir à primeira página correspondente.

## Ler, pesquisar e perguntar

1. Em **Consulta**, abra **TypeScript · Handbook** na lista de leitura integral ou selecione qualquer título na **Biblioteca**.
2. Digite “Como funcionam os genéricos no TypeScript?” no campo do livro e pressione Enter ou clique em **Pesquisar**. A busca percorre o volume inteiro e abre o resultado mais relevante, independentemente da página visível.
3. Confira o resumo ou trecho acima da fonte. Use as setas ao lado do contador para percorrer as páginas encontradas. **Recolher** libera espaço para leitura. Se você folhear o livro, clique no número da página ao lado do resultado para voltar à passagem.
4. Faça outra pergunta no mesmo campo, como “Como usar interfaces?”. A nova pesquisa consulta o livro inteiro. **Ctrl+F** foca o campo. **Busca exata** ou **Shift+Enter** localiza a expressão completa, ignorando maiúsculas e acentos do português.
5. **Anterior** e **Próxima** folheiam o documento. Para saltar a uma página, digite o número e pressione Enter. O leitor pagina o conteúdo localmente em trechos de até 2.400 bytes. Os números podem diferir da publicação original.
6. **Fonte** copia o endereço de origem ou o nome do arquivo pessoal. **Copiar página** copia o texto. Para ver o Markdown, escolha **Texto puro**. **Levar ao chat** é opcional e vincula o livro inteiro à conversa. **Ctrl+K** volta à consulta rápida.

No acervo oficial de TypeScript, perguntas sobre um tema reconhecido podem abrir o volume que explica o recurso, mesmo que o livro atual mencione seu nome de passagem. A troca só acontece após conferir o trecho. Para procurar uma ocorrência, use “Onde aparece…” ou **Busca exata**. Nas demais perguntas, o leitor e o chat procuram primeiro no livro ativo e depois nos volumes relacionados da mesma coleção. Por exemplo, “Qual a utilidade dos mappers?” no Handbook abre **Content Mappers** e permite perguntar “Como configurar?” na sequência. **Livro inicial** volta ao volume e à página de partida. Para consultar o recurso de tipos do Handbook, pergunte sobre **tipos mapeados**. A busca exata e as consultas em documentos pessoais ficam no próprio volume.

Na tela do Kimi, experimente “Como funcionam os content mappers?” e depois “Como configurar?”. A busca reconhece alguns temas de TypeScript e ECMAScript e abre o volume correspondente. Para os demais, selecione primeiro o documento na biblioteca.

A busca local mostra um resumo escrito em português quando há uma nota sobre o tema e a passagem correspondente está no volume. Para as demais consultas ao documento, compara passagens que contêm os termos relevantes e cita o trecho no idioma original. A busca também considera trechos curtos que atravessam linhas e páginas. Se faltar evidência, tente termos do próprio manual. Perguntas abertas, traduções e inferências sobre vários parágrafos têm cobertura limitada.

**Continuação experimental** fica disponível sem um documento vinculado. Ela ativa o modelo por um envio e pode produzir frases em inglês alheias ao texto. O Kimi 0.40B tem contexto de 4.096 tokens e foi treinado para completar texto. A busca de respostas é independente dos pesos. A importação não treina o modelo.

## Importar um manual

Clique em **+ Importar**, selecione **Escolher arquivo** no Windows ou informe o caminho.
Também é possível arrastar um arquivo para a janela dos manuais ou do Kimi.
Aceita `.txt`, `.md` e `.markdown` em UTF-8 de até 16 MiB. Clique em **Converter e abrir**.
O original não é modificado. O leitor cria uma cópia local pesquisável e a exibe em **Meus manuais**.
Conteúdos idênticos reutilizam a mesma cópia. Se o conteúdo mudar, a nova importação cria outro volume.

A pasta pessoal é `%LOCALAPPDATA%\SmolMoE\manuais` no Windows e `$XDG_DATA_HOME/smolmoe/manuais`
ou `~/.local/share/smolmoe/manuais` nos demais sistemas. Os documentos são texto local sem criptografia.
Não é preciso copiar arquivos pessoais para a pasta do programa. **Atualizar** relê a lista de manuais.

## Acervo fornecido

Os textos técnicos estão no idioma das fontes, principalmente inglês. O catálogo rápido inclui resumos em português.

| Coleção | Conteúdo |
| --- | --- |
| RFC Editor | 53 textos originais completos. Incluem [semântica HTTP](https://www.rfc-editor.org/rfc/rfc9110.html), [cache](https://www.rfc-editor.org/rfc/rfc9111.html), [HTTP/1.1](https://www.rfc-editor.org/rfc/rfc9112.html), [HTTP/2](https://www.rfc-editor.org/rfc/rfc9113.html), [HTTP/3](https://www.rfc-editor.org/rfc/rfc9114.html), QUIC, HPACK, QPACK, DNS, JSON e WebSocket. Alguns documentos são históricos. |
| Ecma International | [ECMA-262, 17ª edição](https://262.ecma-international.org/17.0/) e [ECMA-402, 13ª edição](https://402.ecma-international.org/13.0/). Edições de 2026 convertidas em texto. Os HTML originais estão em `manuais/fontes`. Para diagramas e detalhes tipográficos, consulte a edição original. |
| Microsoft TypeScript | 327 arquivos Markdown em 15 volumes. Incluem Handbook, referência, TSConfig, módulos, declarações, tutoriais e notas de versão. A conversão reúne o texto em inglês e retira os metadados de publicação. Não reproduz o ambiente interativo do site. [Revisão de origem](https://github.com/microsoft/TypeScript-Website/tree/0f42ac73308b35e5d595f1a6d8c593e59be05054). Os avisos e licenças ficam em `manuais/fontes`. |

## Gerar e verificar

Na raiz do projeto, `make manuais-biblioteca` baixa as fontes com Bun e Python 3, verifica SHA-256 e produz os volumes em `manuais/biblioteca`.
O gerador usa apenas a biblioteca padrão do Python. A primeira execução requer internet. Para regenerar o catálogo rápido, use `make manuais-todos`.
Para gerar a janela, execute `make kimi-k3-q5-gui` ou `make kimi-k3-gui`. O executável procura a pasta `manuais` ao lado dele e depois um nível acima.

Cada `.smdoc` começa com uma linha de identificação com quatro campos separados por tabulação. São a versão SMDOC1, a coleção, o título e a fonte. O restante é texto UTF-8. O índice `index.tsv` lista os metadados para que a janela não abra os volumes durante a listagem.
O catálogo `.smman` mantém seu formato anterior. As duas coleções funcionam de forma independente.

Para reproduzir o teste no PowerShell com o acervo instalado, compile o executável de testes da sessão e rode o comando abaixo.

```powershell
make build/test-gui-session.exe
bun scripts/manuais/medir.ts
```

O teste lê todos os volumes, recompõe cada conteúdo byte a byte, valida limites UTF-8 e testa a importação em uma pasta temporária.
O comando repete o teste três vezes e grava `build/biblioteca-metricas.json`. Os critérios adotados para este computador são pelo menos 70 volumes completos, até 100 ms para listar o índice, até 150 ms no percentil 95 de abertura na primeira rodada e até 50 ms nas duas repetições.
Na ECMA-262, o percentil 95 de 100 buscas deve ficar em até 20 ms. O percentil 95 indica o tempo em que pelo menos 95% das operações terminaram. A primeira rodada não força a limpeza do cache do sistema.

Os tempos medem o leitor nativo. Não incluem a abertura do modelo, a renderização da tela nem a geração de tokens.

## Teste das perguntas

Com os volumes instalados e o Q5 disponível, execute `make testar-perguntas`. O teste usa a sessão nativa da janela, sem desenhar os quadros. A primeira bateria reúne 100 sequências de dez perguntas sobre Content Mappers, 8.000 buscas por três termos extraídos dos volumes e 1.000 buscas com termos alheios ao trecho. Para cada citação, o teste procura o texto retornado na página indicada. A segunda bateria repete 10.000 vezes “Como funciona os content mappers?” e verifica a presença da explicação e da passagem de apoio.

O teste exige que as duas baterias terminem sem geração de tokens. Os tempos incluem o envio da pergunta e a leitura do estado da sessão. Essas medições avaliam regressões da busca local. Elas não medem fluência do modelo, precisão em perguntas abertas ou latência de renderização.

## Teste de troca entre volumes

Execute `make testar-volumes` com a coleção de TypeScript instalada e o modelo Q5 disponível. São 1.000 conversas de dez perguntas. A bateria combina 315 formulações em português com diferentes páginas de 14 livros de partida. Uma sequência começa na página 90 do Handbook com “Qual a utilidade dos mappers?”.

O teste confere a explicação, o arquivo de origem e a passagem na página citada. Uma pergunta sem resposta deve preservar a fonte anterior. Ao retornar ao livro inicial, a sessão deve recuperar a página de partida e manter a conversa. A aprovação exige 10.000 consultas corretas, 1.000 retornos corretos e nenhuma geração livre. O resultado mede casos conhecidos de busca e navegação, não a precisão em perguntas inéditas.

A busca nos volumes relacionados cria um índice compacto em memória quando precisa consultar cada arquivo. O índice serve para descartar volumes sem os termos pedidos. A resposta continua dependendo da leitura do texto. Se a data de modificação de um volume mudar, a próxima consulta a ele reconstrói o índice. **Atualizar** na biblioteca também limpa o índice do leitor.
