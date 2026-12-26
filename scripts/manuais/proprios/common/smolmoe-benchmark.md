# smolmoe-benchmark

> Manual do experimento local de recuperação de páginas no smolmoe.
> Veja docs/EXPERIMENTACAO-LOCAL.md para interpretar os resultados e adaptar o catálogo.

- Medir o acerto de páginas, exemplos e recusas no modo preciso:

`python3 scripts/manuais/benchmark-topicos.py --binario build/smolmoe --saida build/experimento/preciso`

- Medir a latência e a relevância quando o modo rápido é ativado:

`python3 scripts/manuais/benchmark-topicos.py --binario build/smolmoe --modo rapido --saida build/experimento/rapido`

- Consultar este guia no catálogo sem carregar modelo:

`build/smolmoe --buscar-manual --manuais manuais/todos.smman --prompt smolmoe-benchmark`
