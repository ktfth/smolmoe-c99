import { readFileSync } from "node:fs";
import { parseQbp } from "./smoe/qbp";
import { KIMI_CONFIG } from "./smoe/kimi";
import type { Resultado } from "./kimi-pt-br";

export function resumo(linhas: Resultado[]) {
  return {
    casos: linhas.length,
    preferiuCorreta: linhas.filter(r => r.logitCorreta > r.logitAlternativa).length,
    empates: linhas.filter(r => r.logitCorreta === r.logitAlternativa).length,
    gerouCorreta: linhas.filter(r => r.previsto === r.idCorreta).length,
  };
}

const nomes: Record<string, string> = {
  "ser-presente": "Verbo ser no presente", "ser-passado": "Verbo ser no passado",
  "adjetivo-numero": "Adjetivo no singular e no plural", "adjetivo-genero": "Adjetivo no masculino e no feminino",
  ordinal: "Numerais ordinais", "possessivo-singular": "Possessivos no singular", "possessivo-plural": "Possessivos no plural",
  crase: "Crase", tempo: "Tempo decorrido e futuro", "mas-mais": "Mas ou mais", "esta-acentuacao": "Está ou esta",
  "e-acentuacao": "É ou e", regencia: "Por ou para", "sob-sobre": "Sob ou sobre", pessoa: "Pessoa verbal",
  quantificador: "Todos ou todas", contracao: "Do ou da", "duracao-dias": "Duração em dias",
  "duracao-anos": "Duração em anos", compreensao: "Compreensão de pedidos",
};

function escapar(s: string) {
  return s.replaceAll("&", "&amp;").replaceAll("<", "&lt;").replaceAll(">", "&gt;");
}

export function pecasKimi() {
  return parseQbp(readFileSync("models/kimi-k3-0.40b/tokenizer.qbp"), KIMI_CONFIG.vocab_size).pieces;
}

export function relatorioHtml(modo: string, dados: Resultado[], pecas: readonly Uint8Array[]) {
  const decoder = new TextDecoder("utf-8", { fatal: true, ignoreBOM: true });
  function token(id: number) {
    const bytes = pecas[id];
    if (!bytes) throw Error("Token inválido " + id);
    try { return escapar(JSON.stringify(decoder.decode(bytes))); }
    catch { return "0x" + Buffer.from(bytes).toString("hex"); }
  }
  function linha(r: Resultado) {
    const acerto = r.logitCorreta > r.logitAlternativa;
    const opcao = r.logitCorreta === r.logitAlternativa ? "empate" : acerto ? r.correta : r.alternativa;
    return `<tr class="${acerto ? "ok" : "erro"}"><td>${escapar(r.entrada)}<small>${escapar(r.id)}</small></td>
      <td>${escapar(r.correta)}</td><td>${escapar(opcao)}</td><td><code>${token(r.previsto)}</code></td></tr>`;
  }
  const taxa = (n: number, total: number) => (n / total).toLocaleString("pt-BR", { style: "percent", maximumFractionDigits: 2 });
  function placar(itens: Resultado[]) {
    const { casos: n, preferiuCorreta: pares, gerouCorreta: livres } = resumo(itens);
    return `<span>Entre duas <b>${taxa(pares, n)}</b> (${pares}/${n})</span>
      <span>Geração livre <b>${taxa(livres, n)}</b> (${livres}/${n})</span>`;
  }
  const grupos = [...new Set(dados.map(r => r.grupo))].map(grupo => {
    const itens = dados.filter(r => r.grupo === grupo);
    return `<details><summary><strong>${escapar(nomes[grupo] ?? grupo)}</strong>${placar(itens)}</summary>
      <div><table><thead><tr><th>Entrada</th><th>Gabarito</th><th>Entre duas</th><th>Token livre</th></tr></thead>
      <tbody>${itens.map(linha).join("")}</tbody></table></div></details>`;
  });
  return `<!doctype html><html lang="pt-BR"><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<meta http-equiv="Content-Security-Policy" content="default-src 'none'; style-src 'unsafe-inline'">
<title>Kimi K3 0.40B · Português brasileiro</title>
<style>
body{max-width:980px;margin:auto;padding:3vw;background:#f6f7f9;color:#16273a;font:16px/1.5 system-ui,sans-serif}
h1{line-height:1.15;margin:.3em 0}p{max-width:80ch}header,details{background:white;border:1px solid #d8e1e6;border-radius:10px;margin:.6em 0}
header,summary{padding:1em}header{background:#14334a;color:white}header b{color:#89e5cf;font-size:1.3em}
summary{cursor:pointer}summary:hover{background:#e5f3f4}strong{display:inline-block;width:36%}
span{display:inline-block;font-size:.9em;font-variant-numeric:tabular-nums;min-width:29%}b,.ok td:nth-child(3){color:#006d5a}
.erro td:nth-child(3){color:#a0321b}div{overflow:auto;max-height:60vh}table{border-collapse:collapse;width:100%;text-align:left}
th,td{padding:.6em;border-top:1px solid #dde5ea}th{position:sticky;top:0;background:#edf1f4}
small{display:block;color:#546476}code{white-space:pre}input:checked~details .ok{display:none}
@media(max-width:860px){strong{width:85%}span{display:block;margin-left:1em}}
</style>
<header>SmolMoE · Kimi K3 0.40B · ${escapar(modo.toUpperCase())}<h1>Português brasileiro</h1>${placar(dados)}</header>
<p><b>Entre duas</b> compara a pontuação do gabarito com a de uma alternativa. O modelo só vê a entrada.
Escolher sempre a mesma opção em cada grupo rende 50%.</p>
<p><b>Geração livre</b> exige que o próximo token coincida com o gabarito.
Outras continuações podem ser válidas. As aspas preservam os espaços e fragmentos incompletos aparecem em hexadecimal.</p>
<p>Abra um grupo para ver os casos.</p>
<input type="checkbox" id="filtro"> <label for="filtro">Mostrar apenas erros e empates entre duas opções</label>
${grupos.join("\n")}</html>`;
}
