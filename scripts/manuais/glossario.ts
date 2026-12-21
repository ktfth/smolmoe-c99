/**
 * Portuguese words of a question -> the English words of tldr's descriptions
 * they stand for. The search folds and stems both sides with the command
 * book's stemmer (scripts/cmdcheck/livro.ts), so one form of each word is
 * enough ("senha" also finds "senhas"). Written for maintenance and security
 * questions; a word not here only matches the Portuguese pages.
 */
export const GLOSSARIO: Readonly<Record<string, readonly string[]>> = {
  arquivo: ["file"], pasta: ["directory", "folder"], diretorio: ["directory"], caminho: ["path"],
  disco: ["disk", "drive"], particao: ["partition"], espaco: ["space"], livre: ["free"], tamanho: ["size"],
  memoria: ["memory"], processo: ["process"], servico: ["service"], usuario: ["user"], grupo: ["group"],
  senha: ["password"], permissao: ["permission"], dono: ["owner"], rede: ["network"], porta: ["port"],
  endereco: ["address"], interface: ["interface"], conexao: ["connection"], conectar: ["connect"],
  servidor: ["server"], cliente: ["client"], dominio: ["domain"], nome: ["name"], host: ["host"],
  pacote: ["package", "packet"], instalar: ["install"], remover: ["remove"], atualizar: ["update", "upgrade"],
  listar: ["list"], mostrar: ["show", "display"], exibir: ["display", "show"], procurar: ["search", "find"],
  buscar: ["search", "find"], encontrar: ["find"], copiar: ["copy"], mover: ["move"], apagar: ["delete", "remove"],
  excluir: ["delete"], criar: ["create"], editar: ["edit"], renomear: ["rename"], comprimir: ["compress"],
  compactar: ["compress", "archive"], descompactar: ["extract", "decompress"], extrair: ["extract"],
  baixar: ["download"], enviar: ["send", "upload"], receber: ["receive"], iniciar: ["start"], parar: ["stop"],
  reiniciar: ["restart", "reboot"], desligar: ["shutdown", "power"], imediatamente: ["immediately"],
  maquina: ["machine", "computer"], computador: ["computer", "machine"], matar: ["kill"], ler: ["read"], escrever: ["write"],
  contar: ["count"], ordenar: ["sort"], comparar: ["compare", "diff"], verificar: ["check", "verify"],
  conferir: ["check", "verify"], testar: ["test"], monitorar: ["monitor"], registro: ["log", "record"],
  historico: ["history"], data: ["date"], hora: ["time"], tempo: ["time"], hoje: ["today"],
  agendar: ["schedule"], tarefa: ["task", "job"], variavel: ["variable"], ambiente: ["environment"],
  texto: ["text"], linha: ["line"], palavra: ["word"], coluna: ["column"], saida: ["output"], entrada: ["input"],
  aberta: ["open"], aberto: ["open"], fechado: ["closed"], ativo: ["active"], versao: ["version"],
  sistema: ["system"], operacional: ["operating"], kernel: ["kernel"], modulo: ["module"], driver: ["driver"],
  imagem: ["image"], foto: ["photo", "image"], fotos: ["photos", "images"], dispositivo: ["device"], dispositivos: ["devices"], video: ["video"], audio: ["audio"], certificado: ["certificate"], chave: ["key"],
  criptografar: ["encrypt"], descriptografar: ["decrypt"], assinatura: ["signature"], assinar: ["sign"],
  hash: ["hash"], quebrar: ["crack", "break"], forca: ["force"], bruta: ["brute"], dicionario: ["wordlist", "dictionary"], adivinhar: ["guess"], credenciais: ["credentials"],
  lista: ["list", "wordlist"], ataque: ["attack"], alvo: ["target"], escanear: ["scan"], varrer: ["scan", "sweep"],
  varredura: ["scan"], vulnerabilidade: ["vulnerability"], explorar: ["exploit"], exploit: ["exploit"],
  falha: ["vulnerability", "exploit"], injecao: ["injection"], banco: ["database"], dados: ["data", "database"],
  tabela: ["table"], site: ["website", "site"], pagina: ["page"], url: ["url"], requisicao: ["request"],
  resposta: ["response"], cabecalho: ["header"], subdominio: ["subdomain"], sub: ["sub"], diretorios: ["directories"],
  fuzzing: ["fuzz"], fio: ["wireless", "wifi"], wifi: ["wifi", "wireless"], captura: ["capture"],
  capturar: ["capture"], trafego: ["traffic"], sniffar: ["sniff"], farejar: ["sniff"], monitoramento: ["monitor"],
  modo: ["mode"], handshake: ["handshake"], autenticacao: ["authentication"], login: ["login"], sessao: ["session"],
  shell: ["shell"], reverso: ["reverse"], escuta: ["listen"], escutar: ["listen"], ouvir: ["listen"],
  payload: ["payload"], gerar: ["generate"], carga: ["payload", "load"], tunel: ["tunnel"], proxy: ["proxy"],
  anonimo: ["anonymous"], mac: ["mac"], aleatorio: ["random"], ip: ["ip"], rota: ["route"], dns: ["dns"],
  consulta: ["query", "lookup"], consultar: ["query", "lookup"], registros: ["records"], transferencia: ["transfer"],
  zona: ["zone"], compartilhamento: ["share"], compartilhado: ["shared"], firewall: ["firewall"], regra: ["rule"],
  bloquear: ["block"], liberar: ["allow"], permitir: ["allow"], negar: ["deny"], log: ["log"], depurar: ["debug"],
  binario: ["binary"], desmontar: ["disassemble"], depurador: ["debugger"], metadados: ["metadata"],
  esconder: ["hide"], escondido: ["hidden"], oculto: ["hidden"], recuperar: ["recover"], forense: ["forensic"],
  identificar: ["identify"], tipo: ["type"], deteccao: ["detection"], detectar: ["detect"],
  rapido: ["fast", "quick"], agressivo: ["aggressive"], silencioso: ["quiet", "stealth"], furtivo: ["stealth"],
  todas: ["all"], todos: ["all"], primeira: ["first"], ultima: ["last"], maior: ["largest", "biggest"],
  recursivo: ["recursive", "recursively"], recursivamente: ["recursively"], oculta: ["hidden"], uso: ["usage"],
  cpu: ["cpu"], temperatura: ["temperature"], bateria: ["battery"], hardware: ["hardware"], montar: ["mount"],
  formatar: ["format"], backup: ["backup"], copia: ["copy", "backup"], seguranca: ["security"], sincronizar: ["sync"],
};

/* English words that say nothing about the task: left out of the descriptions' stems. */
export const EN_STOP = new Set(("the a an of to and or in on at by for from with without into onto as is are be " +
  "it its this that these those all any each given specific specified using use used via current one two " +
  "only also then than if when which who whose their them they you your can will may").split(" "));
