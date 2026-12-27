# Inventário local

Entenda o que o smolmoe-inventario registra em máquinas Linux e Windows e como comparar dois relatórios.

Fotografa, só lendo, o que importa para a defesa de uma máquina Linux ou Windows, e mostra o que mudou desde a última
fotografia. O que segue vale para o Linux; o Windows tem [a sua seção](https://smolmoe-c99.aldeia-viva.com.br/inventario/#windows). Não usa modelo, não executa outros programas, não acessa a rede e não altera nada.

```sh
make inventario                                        # o programa e os testes dele (fora de `make`)
sudo build/smolmoe-inventario --saida base.txt         # fotografia de referência
sudo build/smolmoe-inventario --saida hoje.txt
build/smolmoe-inventario --comparar base.txt hoje.txt  # 0: nada mudou, 1: mudou, 2: erro
```

O relatório é gravado com permissão `0600` (é a visão de root sobre a máquina), por um arquivo temporário exclusivo
renomeado no fim.

Saída de `--comparar`:

```text
+	porta	tcp 0.0.0.0:4444	processo=nc uid=1000 exposta=sim
+	inicio	/etc/cron.d/miner	sha256=3f1c...
~	config	/etc/ssh/sshd_config	modo=0644 dono=0 sha256=aaaa... -> modo=0644 dono=0 sha256=bbbb...
+	nota	sem acesso: /etc/sudoers.d	
-	usuario	bob	uid=1001 shell=/bin/bash
```

## O que entra no relatório

| Categoria | Fonte | Por quê |
|---|---|---|
| `porta` | `/proc/net/{tcp,tcp6,udp,udp6}` + `/proc/*/fd` | Serviço novo escutando; `exposta=sim` quando não é só loopback |
| `usuario` | `/etc/passwd` | Contas com shell de login ou uid 0 |
| `admin` | `/etc/group` + gid de `/etc/passwd` | Membros de `root`, `sudo`, `wheel`, `admin`, `docker`, `lxd`, `libvirt`, `disk` (todos equivalem a root ou leem discos), listados no grupo ou com ele como grupo primário |
| `suid` | `/usr`, `/bin`, `/sbin`, `/opt`, `/etc` | Binários SUID/SGID com modo, dono e SHA-256 completo: um novo, ou um trocado, é sinal forte |
| `gravavel` | as mesmas pastas | Arquivos e pastas graváveis por todos (sem sticky bit) |
| `inicio` | cron, systemd (`/etc` e `~/.config`, `~/.local/share`), `rc.local`, `init.d`, `rc?.d`, `profile.d`, autostart, `.bashrc`/`.bash_profile`/`.bash_login`/`.profile`/`.zshrc` dos usuários, `ld.so.preload` | Onde persistência costuma ser plantada; arquivos com modo, dono e hash; links com o destino e o hash do arquivo de destino (um serviço habilitado por link muda no destino) |
| `config` | `sshd_config`, `sudoers`, `pam.d`, `hosts`, `ld.so.conf`, `nsswitch.conf` | Mudança em configuração de segurança |
| `chave_ssh` | `~/.ssh/authorized_keys` de cada usuário | Quem entra sem senha e com que opções (`command=`, `from=` por extenso); chave nova é o primeiro lugar a olhar |
| `alerta` | — | Outro usuário com uid 0, conta sem senha (`/etc/shadow`), `ld.so.preload` presente; `conta_anormal` (conta que a glibc aceita mas que está escrita fora do padrão ou não cabe no relatório), `grupo_anormal` (grupo de admin com outro nome ou outro gid, ou cuja linha não pôde ser lida), `shadow_anormal` e `chave_anormal` (linha do shadow ou de `authorized_keys` que não pôde ser lida), `nao_regular` (FIFO, socket, dispositivo ou pasta no lugar de um arquivo esperado) |

Linhas começando com `#` (host, data) não entram na comparação, com uma exceção: as **notas** (`# nota:`, caminhos
sem acesso, sistemas de arquivos montados dentro das pastas verificadas, erros de leitura) entram, como itens
`nota`. Perder cobertura é uma mudança, e o `--comparar` também avisa quando o relatório novo tem notas.

## Uso diário com cron

```sh
# /etc/cron.d/inventario  (como root)
15 6 * * * root /usr/local/bin/smolmoe-inventario --saida /var/lib/inventario/hoje.txt && /usr/local/bin/smolmoe-inventario --comparar /var/lib/inventario/base.txt /var/lib/inventario/hoje.txt > /var/lib/inventario/mudancas.txt
```

Quando uma mudança for sua (atualização de pacote, porta nova de propósito), confira e promova: `cp hoje.txt base.txt`.

## Disco de outra máquina

`--raiz /mnt/disco` lê um sistema montado, por exemplo o disco de uma máquina suspeita, sem iniciá-la. Portas
ficam de fora (não há `/proc`), e o relatório registra isso como nota. Links simbólicos da imagem que levam para
fora dela (`/home -> /home`, `/etc/passwd -> /etc/passwd`) não são seguidos: viram nota `fora da raiz`, para o
relatório não descrever a máquina que faz a análise. Uma raiz inexistente ou sem `/etc/passwd` é erro (código 2) e
nenhum relatório é gravado.

## O que o relatório garante

- **Nenhuma conta que a glibc aceita some** (nos arquivos locais; veja os limites). `/etc/passwd`, `/etc/shadow` e
  `/etc/group` são lidos como o `nss_files` da glibc lê:
  - os brancos antes da linha são pulados, quantos forem, e comentários também;
  - campos que faltam ficam vazios, e a linha termina no primeiro byte nulo;
  - o `\r` final fica no último campo;
  - o uid, o gid e os números do shadow passam pelo `strtoul` e precisam caber em 32 bits (`-0`, `+0`, ` 0` e
    `000` são 0; `4294967296` e `-1`, que dá a volta para além de 32 bits, fazem a glibc recusar a linha);
  - o shadow segue o parser da glibc (de 5 a 9 campos, conferido campo a campo com a `fgetspent`);
  - até um defeito da glibc 2.30+ é reproduzido: uma linha recuada que termina sem `\n` (a última) ou que tem byte
    nulo é lida com os últimos bytes repetidos, como o PAM a lê.

  Conta escrita fora do padrão, com campo grande demais, em linha de mais de 8 KB ou sem nome vira alerta
  `conta_anormal` com o nome (cortado e marcado se preciso), o uid e o número da linha. Linha que a glibc recusa vira
  nota com o número da linha, uma por linha, para duas nunca virarem uma só no `--comparar`.
- **Grupo de admin é pelo gid, não só pelo nome.** O `initgroups` junta todo gid em que o usuário aparece, e o sudo
  casa `%sudo` pelo gid do `getgrnam` e pelo nome do `getgrgid`. Por isso conta como grupo de admin toda linha com o
  nome de um, ou com o gid de uma linha que tem esse nome. Outro nome com esse gid, ou outro gid com esse nome, vira
  alerta `grupo_anormal`, e os membros aparecem como `admin` do grupo canônico. Os membros são lidos como o
  `initgroups` lê, porque é ele que dá o privilégio ao login, ao sshd e ao sudo:
  - linha inteira, sem a cauda repetida;
  - brancos antes de cada membro pulados;
  - linhas comentadas também: `#x:x:27:ana` dá o sudo à ana, embora o `getent` não mostre a linha, e vira alerta.
- **Nada inventado.** Uma linha longa nunca é partida: o resto dela não vira outra conta. Linha de `authorized_keys`
  ou de grupo de admin que não dá para ler inteira vira alerta; opções entre aspas em `authorized_keys` são lidas
  como o sshd lê; portas em `/proc/net` precisam ter exatamente 4 dígitos hex.
- **Não trava e não abre o que não é arquivo.** Abrir já é um ato: o `/dev/watchdog` arma na abertura, uma fita
  rebobina. Por isso o tipo é conferido antes de abrir e de novo no descritor aberto (o mesmo arquivo).
  - FIFO, socket, dispositivo (um link para `/dev/zero`) ou pasta no lugar de um arquivo esperado vira alerta
    `nao_regular`, sem ser aberto. O sshd também recusa esses tipos.
  - O hash abre com `O_NOFOLLOW`.
  - Na máquina viva, rodando como root, os arquivos das homes (`authorized_keys`, `.bashrc` etc.) são abertos como o
    dono (grupos, egid e euid), como o sshd faz. Um link trocado depois da conferência não faz o root abrir o que só
    o root pode. Se a troca não pega, o arquivo não é aberto.
  - Cada arquivo de texto é lido até 64 MiB e cada hash cobre até 256 MiB: um arquivo esparso de 1 TB no `$HOME` de
    um usuário vira nota, em vez de prender a execução do root.
  - Com `--raiz`, o arquivo aberto é o caminho que o `realpath` confirmou dentro da imagem.
  - O `--comparar` aceita arquivo comum ou pipe (`--comparar base.txt <(ssh host smolmoe-inventario)`).
- **Linhas limitadas.** Nenhum item passa de 8191 bytes: campos enormes são cortados sem partir caractere UTF-8 e
  marcados com ` [cortado]`; muitos detalhes na mesma chave terminam em `, ...`. Todo relatório que o programa
  escreve, o `--comparar` lê.
- **Relatório danificado é recusado**, nunca lido pela metade: linha sem dois tabs, com byte de controle ou longa
  demais, ou um número de itens diferente do declarado no cabeçalho (arquivo cortado).

Como é testado (`tests/test_inventory.c`, roda em `make inventario` e sob ASan/UBSan no CI, pelo `make sanitize`):
sistemas aleatórios com o resultado esperado calculado à parte no teste (oráculo: nem item a mais nem a menos);
fuzz dos arquivos do sistema (passwd, group, shadow, `/proc/net`, `authorized_keys`) com checagem de que cada item
aponta para algo que está na entrada e, onde há glibc, de que toda conta com uid 0 que a própria `fgetpwent` lê e
toda senha vazia que a `fgetspent` lê aparecem no relatório; FIFOs (sem escritor e com um escritor de bytes nulos sem fim) e arquivos esparsos de 4 GiB,
coletados num processo filho com 5 s de limite; fuzz do leitor de relatórios e do diff (aplicar o diff ao relatório
antigo precisa dar o novo). `SM_FUZZ_ITERS=20000 build/test-inventory` roda uma bateria maior.

## Limites

- **Como usuário comum** não lê `/etc/shadow`, crontabs de outros usuários nem o dono de sockets de outros processos;
  esses caminhos aparecem como notas. Rode como root.
- **Não detecta rootkit de kernel:** um kernel comprometido pode mentir em `/proc` e no sistema de arquivos. Para isso,
  rode `--raiz` a partir de um sistema limpo (pendrive) contra o disco montado.
- **Binário comum trocado passa batido.** Só os SUID/SGID têm hash: um `sshd`, `pam_unix.so` ou libc substituído
  (o trojan de userland clássico) não aparece no `--comparar`. Também ficam de fora `modprobe.d`, `udev/rules.d`,
  `update-motd.d`, `apt.conf.d`, `NetworkManager/dispatcher.d` e `~/.ssh/rc`. Para verificar pacotes, use o
  gerenciador da distribuição (`debsums`, `rpm -Va`) a partir de um sistema limpo.
- **A leitura reproduz a glibc 2.30 em diante** (conferida na 2.39). Em musl (Alpine) ou numa glibc mais antiga, a
  própria máquina pode ler uma linha fora do padrão de outro jeito: a cauda repetida de uma linha recuada, por
  exemplo, só existe na glibc 2.30+. Uma conta assim pode sair como nota em vez de alerta, ou o contrário. A musl
  não tem comentário no `/etc/passwd`: para ela, `#evil:x:0:0::/root:/bin/sh` (sete campos, uid e gid só com
  dígitos ou vazios) é uma conta que o `getpwnam` acha, de qualquer comprimento, com o uid módulo 2^32. O inventário
  a registra como nota (`comentário para a glibc, mas conta uid=0 para a musl`, com o uid que a musl lê), não como
  alerta nem como `usuario`, e não confere a senha dela no shadow. O mesmo vale para uma linha com uid ou gid vazio
  (`vazio:x::0::/root:/bin/sh`), que a glibc recusa e a musl lê como 0: a nota diz `não é conta para a glibc, mas
  conta uid=0 para a musl`.
- **Só os arquivos locais.** Contas vindas de outro módulo NSS (LDAP, SSSD, um `libnss_*.so` plantado) não aparecem;
  o `/etc/nsswitch.conf` é acompanhado em `config`, então uma mudança nele aparece no `--comparar`. Linhas `+`/`-`
  do nss_compat em `/etc/passwd` são lidas como contas comuns; o que elas incluem do NIS/LDAP não é consultado.
- **Atualizações de pacote mudam hashes** (`~` em `suid`, `inicio`, `config`). Isso é esperado: confira e promova a base.
- **Portas UDP efêmeras** de alguns programas (clientes mDNS, navegadores) podem aparecer e sumir entre execuções.
- O **número** de itens não tem teto: uma máquina com milhares de binários SUID gera um relatório grande. Cada linha é
  limitada; o arquivo inteiro, não.
- **Guarde a base fora da máquina** (ou assinada): quem tem root pode reescrever `base.txt`.
- Em macOS lê o que existe e deixa o resto de fora.

## Windows

```powershell
make inventario                                                  # o programa e as duas suítes de teste
build\smolmoe-inventario.exe --saida base.txt                    # num terminal de administrador, para ver mais
build\smolmoe-inventario.exe --saida hoje.txt
build\smolmoe-inventario.exe --comparar base.txt hoje.txt        # os mesmos códigos: 0, 1 e 2
```

O formato do relatório e o `--comparar` são os mesmos do Linux. A coleta usa só APIs nativas de leitura (Registro,
gerenciador de serviços, Agendador e WMI por COM, IP Helper, NetAPI, WinVerifyTrust) e não executa nenhum programa.
Precisa do Windows 8 ou mais novo, em 64 bits.

| Categoria | Fonte | O que traz |
|---|---|---|
| `inicio` | `Run` e `RunOnce` em `HKLM` e em cada hive de usuário carregado, nas visões de 64 e de 32 bits (`WOW6432Node`); pasta Inicializar de todos e de cada perfil | Tipo e texto do valor; atalho com hash, destino e argumentos |
| `servico` | Gerenciador de serviços, cruzado com a chave `Services` | Início, conta, comando, `servicedll` (o código real de quem roda no `svchost`) e comando em caso de falha, com `usado=não` quando nenhuma ação o chama |
| `driver` | idem | Início, tipo e imagem. Driver não tem conta |
| `tarefa` | Agendador, com pastas e tarefas ocultas | Habilitada, conta, gatilhos, cada ação na ordem, a DLL dos handlers COM (inclusive a registrada por um usuário) e o hash da definição |
| `wmi_filtro`, `wmi_consumidor`, `wmi_vinculo` | `ROOT\subscription` | Quando dispara, o que roda e a ligação entre os dois |
| `usuario` | Contas locais | SID, ativa, exigência e validade de senha |
| `admin` | Grupo `S-1-5-32-544`, com qualquer nome | SID de cada membro; o nome só quando a conta é local |
| `binario` | Todo arquivo apontado pelos itens acima | SHA-256, assinatura Authenticode (embutida ou por catálogo) e assinante; ou `arquivo=ausente`, `sem-acesso` ou `não-aberto` |
| `porta` (volátil) | IP Helper, TCP em escuta e UDP vinculado, IPv4 e IPv6 | Processo, caminho, serviços do processo e `exposta` |
| `servico_usuario` (volátil) | Cópias de serviço criadas a cada logon (`CDPUserSvc_2cdc32`) | Como `servico`; o modelo, estável, fica em `servico` |
| `tarefa_estado` (volátil) | Agendador | Pronta, em execução, na fila ou desabilitada |

Os outros itens apontam para o `binario` pelo caminho. Um `svchost.exe` atualizado é um `~`, não duzentos.

### O que muda sozinho

As três categorias marcadas como voláteis mudam sem que ninguém mexa na máquina: portas UDP efêmeras e de RPC, sufixo
dos serviços a cada logon, tarefa em execução. As outras não mudam entre duas execuções seguidas (o teste confere).
Entre dias, também mudam sem ataque: atualizações (`binario`, tarefas do Windows Update), notas de usuário com ou sem
sessão aberta, e a diferença entre rodar como administrador ou não. **Compare sempre relatórios feitos do mesmo jeito.**

### O que o relatório garante no Windows

- **Fatos, não veredito.** `assinatura=ausente` ou `inválida` diz o que a verificação local respondeu. Muito programa
  legítimo não é assinado, e há malware assinado.
- **Nenhum caminho de rede encontrado no sistema é aberto.** Abrir `\\servidor\x.exe` já envia as credenciais NTLM de quem roda. Por isso
  caminhos UNC, dispositivos, unidades de rede e arquivos sob demanda (OneDrive) são recusados antes de qualquer
  abertura e viram nota. Junções e links são seguidos à mão, uma pasta por vez, e o destino passa pela mesma regra; as
  pastas do caminho ficam presas enquanto o arquivo é lido, para ninguém trocá-las por um link, e uma pasta que não
  pode ser presa é recusada. (Os arquivos que você mesmo passa ao `--comparar` são abertos como estão.)
- **Assinatura sem consulta à internet:** sem revogação, e só com o que já está em cache nesta máquina. Um certificado
  intermediário que ela nunca viu sai como `cadeia incompleta sem rede`.
- **Atalho não é resolvido.** O destino é lido do arquivo; `IShellLink::Resolve` procuraria na rede e poderia
  regravar o atalho.
- **O programa que o Windows provavelmente abriria.** Caminho com espaço e sem aspas é testado na ordem do
  `CreateProcess` (`C:\Program.exe` antes de `C:\Program Files\...`) e marcado `sem_aspas=sim`. Nome sem pasta é
  procurado em `System32`, na pasta do Windows e no PATH da máquina. A linha original vai sempre junto. As variáveis são as da máquina ou do
  dono da chave, nunca as de quem roda o inventário.
- **Texto estranho não se confunde.** Caractere de controle vira `?` e valor longo é cortado, sempre com o SHA-256 do
  original ao lado. Um item que não cabe na linha começa com `sha256_detalhe=`, do detalhe inteiro. Valor de Registro sem terminador nulo é lido até o fim dos dados.
- **`--saida`** cria um temporário exclusivo com acesso só para o usuário atual e Administradores, e o renomeia pelo
  próprio arquivo aberto. Se falhar, o relatório antigo continua como estava. O SYSTEM não está na lista: um backup que
  roda como SYSTEM pode precisar do privilégio de backup para lê-lo.

### Limites do Windows

- **Sem administrador, há perda que não dá para enumerar.** O gerenciador de serviços e o Agendador omitem, sem erro, o
  que o usuário não pode ver. O relatório abre com uma nota dizendo isso; serviço que aparece no Registro e não na lista
  ganha nota própria.
- **`--saida` recusa FAT32 e exFAT** (a maioria dos pendrives), que não guardam permissões. Grave num disco NTFS e copie
  depois, sabendo que a cópia fica sem proteção. Também recusa pasta de rede.
- **`exposta=sim` quer dizer "fora do loopback"**, não que o firewall deixe chegar até lá. UDP não tem "escuta": entra
  toda porta vinculada, inclusive de quem só envia.
- **Só hives carregados.** As chaves `Run` de um usuário sem sessão ficam de fora, com nota. Dele, é lida a pasta
  Inicializar padrão; se ele a mudou de lugar, só o hive diria.
- **Outros pontos de início ficam de fora:** `Winlogon`, `AppInit_DLLs`, `Image File Execution Options`, pacotes LSA,
  extensões do Explorer e do navegador, perfis do PowerShell, políticas de grupo e outros namespaces do WMI. O argumento
  de um `rundll32` ou `powershell` aparece no comando, mas a DLL ou o script dele não ganha hash.
- **Unidades virtuais** de programas de nuvem que se apresentam como disco local (Google Drive em modo de unidade) não
  se distinguem de um disco, e abrir um arquivo nelas pode baixá-lo.
- **Atualização da lista de raízes:** a verificação pede ao Windows que use só o cache, mas o programa não mede se a
  biblioteca de certificados obedece em todos os casos.
- **Rootkit de kernel** pode mentir para todas essas APIs. O `--raiz`, que lê um disco montado, só existe no Linux.
- **Arquivo maior que 256 MiB**, ou que muda durante a leitura, fica sem hash e sem assinatura, com nota.
- Redirecionar a saída com `>` no Windows PowerShell 5.1 grava UTF-16, que o `--comparar` recusa. Use `--saida`.

Como é testado (`tests/test_inventory_win.c`): textos hostis (sem terminador, bytes ímpares, Unicode, variáveis de outro
usuário, caminho com espaço sem aspas), links e junções reais para a rede e em círculo, arquivo e chave com acesso
negado, assinatura embutida, por catálogo e adulterada, a ACL do relatório, e duas coletas da máquina inteira. A
integração cria um valor de nome aleatório em `HKCU\...\Run` que aponta para um arquivo inexistente, exige a linha
`+` exata no `--comparar` de verdade e o apaga num processo pai, mesmo quando o filho morre no meio. Se o próprio pai for interrompido, ou a
máquina cair, o valor `smolmoe-teste-...` pode sobrar; ele aponta para um arquivo que não existe.

[Documentação](https://smolmoe-c99.aldeia-viva.com.br/inventario/) · [Fonte](https://github.com/ktfth/smolmoe-c99/blob/11f25e47e7d0b19dadd5e428c993ff56af73a6d7/docs/INVENTARIO.md)
