# Estufa do Pingo

Pingo cuida de uma semente em uma estufa ao entardecer. O jogador pode pedir ajuda em português ou acionar os controles da bancada. O primeiro objetivo é fazer a semente brotar com água e luz. O jogador pode continuar até formar uma planta jovem ou recomeçar com outra semente.

## Como a cena funciona

| Pedido | Ação de Pingo | Resultado na cena |
|---|---|---|
| “Molha um pouco a terra.” | Pega o regador e vai até o vaso. | A terra fica úmida. |
| “Tá escuro, acende a luz.” | Vai até a luminária e acende. | A bancada e o vaso recebem luz. |
| “Como tá a plantinha?” | Inclina-se para observar o vaso. | O balão informa os níveis de umidade e luz. |
| “Resolve isso pra mim.” | Pede um pedido mais específico. | O jogador continua com os controles de regar, iluminar e olhar. |

O modelo interpreta o pedido. O estado da planta fica em Lua e determina a animação e a fala de Pingo. Ao interpretar um pedido que muda a cena, a interface apresenta a ação para confirmação. Os controles diretos também funcionam enquanto o modelo está indisponível. Regar terra úmida ou ligar uma luminária acesa mantém o estado atual e produz uma fala coerente.

## Direção de arte

A estufa ocupa a maior parte da janela. As plantas nas laterais emolduram a bancada e deixam espaço para acompanhar o robô. Vidro verde-petróleo e montanhas ao fundo criam contraste com a luz âmbar, o cobre e o esmalte claro de Pingo. Na bancada, gotas e uma poça de luz mostram o efeito das ações. O painel usa texto creme e indica o objetivo, o estado da planta e o próximo passo.

O Pingo tem olhos simples e uma folha na antena para que a silhueta seja legível em movimento. Enquanto a inferência roda, ele continua visível e a interface indica que está pensando.

## Manual e avaliação

O manual fica em [avatar/manual.txt](../avatar/manual.txt) e entra como instrução de sistema no Qwen2.5-1.5B-Instruct Q8. Cada resposta representa uma das quatro ações previstas. A janela mantém o estado e a inferência roda em uma thread de trabalho.

Para evoluir o manual, compare versões com o mesmo conjunto de pedidos inéditos, incluindo paráfrases, recusas explícitas, combinações de ações e pedidos vagos. Conte acertos de interpretação e erros que poderiam disparar ações. Meça, com a janela aberta e o modelo aquecido, o tempo entre enviar o pedido e ver a ação sugerida.

## Arte gerada para o protótipo

Os dois arquivos foram gerados com a ferramenta integrada ImageGen.

### Fundo da estufa

[avatar/assets/greenhouse.png](../avatar/assets/greenhouse.png)

> Use case: stylized-concept. Original 2D game background for Pingo, a tiny robot's greenhouse. 3:2 wide landscape with no text, no UI, no lettering or borders. Painterly premium cozy sci-fi game illustration with softly textured brushwork, warm pink-and-amber late afternoon skies seen through deep blue-green greenhouse glass, layered mountain silhouettes outside, overhead aged brass beams, dense emerald foliage and terracotta planters at far left and right edges. The action must be readable for overlaid sprites: very broad EMPTY flat shallow foreground workbench in dark warm cedar wood fills lower third of frame edge to edge, with clean horizontal top edge around 62% frame height and enough negative space for a robot near center and potted plant on the right, no foreground objects on the bench. Broad uncluttered blurred glass directly behind the central lower half, distinct leaves and purple wildflowers around the outside edges. Side-on view, very light perspective, grounded, inviting, jewel-tone teal with apricot light, elaborate painterly real production art, calm cinematic lighting, no characters, no robots, no central pot, no typography.

### Sprite do Pingo

[avatar/assets/pingo.png](../avatar/assets/pingo.png)

> Use case: stylized-concept. Actual transparent PNG game sprite, full single original friendly tiny robot gardener named Pingo, front view with right face side very slightly visible, legs and feet fully in frame. Rounded cream enamel square TV-like head with large dark petrol glass face and two luminous pistachio oval eyes; small brass stalk with a single young green leaf atop the head, copper screws, fitted dark sage utility torso with one moss-green heart-shaped charging indicator, tiny mechanical mitten hands down on both sides, short cream segmented legs with dark green rubber soles. Detailed believable vintage mechanical materials and softly lit hand-painted cozy game art, softly beveled shapes, highlights from upper left, brass trim, cute calm expression. Clearly readable at 140 px game size. Centered standalone sprite centered with minimal margin, on a truly transparent background with proper alpha, no shadow outside silhouette, no scenery, no props, no words, no border.
