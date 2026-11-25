# Maximo ReX Launcher (v0.1.0, protótipo)

Launcher do Maximo ReX com o visual aprovado (kit V1 da Duda). Fica separado do runtime: não compila,
não altera a build e não toca na Base 3. Só lê a build existente e o `rex-settings.ini`, e escreve nele
as opções que o runtime aceita.

## Como abrir

Dê dois cliques em `MaximoReX-Launcher.cmd`. Ele usa o Python portátil da base Fênix (`toolchain\python`)
e abre a interface numa janela do Microsoft Edge em modo app, com perfil próprio em `data\edge-perfil`.

Também dá para abrir pelo terminal:

```powershell
C:\MaximoRex-Fenix\toolchain\python\python.exe C:\MaximoRex-Fenix\worktrees\launcher\launcher\launcher.py
C:\MaximoRex-Fenix\toolchain\python\python.exe ...\launcher.py --sem-janela   # só o servidor; imprime a URL
```

O servidor fecha sozinho uns 3 minutos depois que a janela é fechada. Se o jogo estiver aberto, ele continua rodando.

## O que funciona

| Área | Situação |
|---|---|
| Início | Arte, versão instalada (lida da build), painel de configurações rápidas e botão **JOGAR** |
| ISO | Escolha pelo diálogo do Windows ou colando o caminho. A verificação confere o ISO 9660, o `SYSTEM.CNF` com `SLES_517.59` e o SHA-256 do dump de referência. A ISO só é lida: nada é copiado. |
| Jogar | Libera só com a build presente e a ISO conferida. O comando é o mesmo do `fenix\run.ps1` (`runner.json` + `--memcard` + `--window`), com o `--disc` apontando para a ISO conferida. A saída do jogo vai para `data\logs\jogo-*.log`. |
| Configurações | Proporção, tela cheia, V-Sync, idioma do jogo, renderizador, anti-serrilhado, CAS, nitidez na redução e contador de FPS, gravados no `rex-settings.ini` da pasta dos saves. Só aceita valores do `host/settings.cpp`. Muda uma linha por vez. Antes da primeira mudança, guarda uma cópia do original em `rex-settings.ini.launcher-bak`. Fica bloqueado com o jogo aberto. |
| Controles | Mostra o mapeamento atual, só para leitura. O remapeamento é no F1 do jogo. |
| Saves | Mostra o Memory Card em uso (`saves\unificado\maximo.ps2`) e abre a pasta. |
| Leia-me | Abre este arquivo. |

## Ainda não implementado

Esses itens aparecem na interface como **EM DESENVOLVIMENTO** e não fazem nada:

- instalação a partir da ISO (gerar a build): hoje é feita pelo `fenix\build.ps1`;
- atualizações;
- Mod Loader;
- backup e restauração de saves;
- troca da pasta dos saves;
- edição dos controles pelo launcher;
- links de Suporte e Discord (nenhum foi confirmado);
- interface em inglês.

## Arquivos

```
launcher\
  MaximoReX-Launcher.cmd   atalho de abertura
  launcher.py              entrada: servidor local + janela do Edge
  rexlauncher\             backend (só biblioteca padrão do Python)
    ambiente.py            raiz Fênix, build padrão (rex-i3), hash da ISO
    preferencias.py        data\launcher-settings.json (separado do rex-settings.ini)
    iso.py                 verificação da ISO
    instalacao.py          estado da build e da ISO
    configuracoes.py       leitura e escrita do rex-settings.ini
    execucao.py            abrir o jogo e registrar o log
    saves.py               Memory Card
    futuros.py             módulos ainda não implementados (o que mostrar e por quê)
    servidor.py            HTTP em 127.0.0.1 com token por sessão
  ui\                      index.html, css\, js\, assets\ (PNGs do kit, sem alteração)
  data\                    (fora do Git) preferências, logs, perfil do Edge
```
