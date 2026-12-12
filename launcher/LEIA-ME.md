# Maximo ReX Launcher (v0.5.0, experimental)

Launcher do Maximo ReX com o visual aprovado (kit V1 da Duda). Instala o jogo a partir da **sua** ISO PAL
(SLES_517.59): a fonte da Base 3 é compilada nesta máquina. A distribuição não contém a ISO, arquivos extraídos do disco
nem gravações de memória do jogo.

## Requisitos

Windows 10/11 64 bits com o Microsoft Edge WebView2 Runtime (já vem no Windows 11 e nos Windows 10 atualizados) e
~1,5 GB livres (1 GB do programa + ~130 MB do jogo instalado + margem). Não precisa instalar Python, Git, compilador nem
SDK: tudo vem na pasta. Funciona offline.

## Como abrir

Dê dois cliques em **`MaximoReX-Launcher.exe`** na pasta da distribuição. A janela é própria: barra de título do kit,
minimizar, maximizar/restaurar, fechar, arrastar e redimensionar, sem abrir o navegador. Preferências e logs do launcher
ficam em `%LOCALAPPDATA%\MaximoReX\Launcher`.

Sem o WebView2 Runtime, o exe oferece a página oficial de download da Microsoft ou o **modo compatível** (janela do
Microsoft Edge, como na v0.2.1), que também pode ser aberto por `MaximoReX-Launcher (modo compatível).cmd`.

## Instalar

Página **Jogar**:
1. **ISO:** Procurar… → a ISO é conferida (ISO 9660, SLES_517.59, SHA-256 do dump de referência). ISO modificada é recusada.
2. **Pasta de instalação:** vazia, ou uma instalação anterior do Maximo ReX. Espaços e acentos funcionam.
3. **Instalar:** ~1 a 2 minutos, com a etapa e a porcentagem reais. Log completo em `<pasta>\logs\`.

Depois: **Verificar e reparar** confere os arquivos e refaz só o que falta; **Retomar** continua uma instalação
interrompida (ou com o launcher fechado no meio); **Reinstalar** recompila do zero e só substitui a instalação atual quando a
nova termina. A pasta `saves\` (Memory Card e `rex-settings.ini`) nunca é alterada pelo instalador. Nada é apagado: builds
incompletas ou substituídas vão para `<pasta>\descartadas\`, que você pode apagar quando quiser.

Fechar o launcher não fecha o jogo. Se houver uma instalação em andamento, o launcher pergunta antes; ela é interrompida de
forma limpa e pode ser retomada.

## O que funciona

| Área | Situação |
|---|---|
| Início | Arte, versão instalada, configurações rápidas e botão **JOGAR** |
| Instalação | ISO conferida, pasta e espaço livre conferidos, ferramentas conferidas, compilação com progresso real, retomar, reparar e reinstalar |
| JOGAR | Liberado só com a instalação verificada e a ISO conferida. A saída do jogo vai para `<pasta>\logs\jogo-*.log`. |
| Configurações | Proporção, tela cheia, V-Sync, idioma do jogo, renderizador, anti-serrilhado, CAS, nitidez na redução e contador de FPS, gravados no `<pasta>\saves\rex-settings.ini`. Só aceita valores do runtime. Backup do original em `rex-settings.ini.launcher-bak`. Fica bloqueado com o jogo aberto. |
| Controles | Mapeamento atual, só para leitura. O remapeamento é no F1 do jogo. |
| Saves | Mostra o Memory Card (`<pasta>\saves\maximo.ps2`) e abre a pasta. |

## Diferença em relação à build de desenvolvimento

A distribuição não leva as gravações de memória que a bancada usa para pré-compilar overlays e programas de vetor (são
dumps do jogo). O jogo compila esse código na primeira vez que precisa dele, com o clang da distribuição, e pode ter uma
breve pausa nesses momentos. Os testes de regressão oficiais (boot, checkpoint e movimento 16:9) deram quadros idênticos às
referências.

## Ainda não implementado

Esses itens aparecem na interface como **EM DESENVOLVIMENTO** e não fazem nada:

- atualizações;
- Mod Loader;
- backup e restauração de saves;
- troca da pasta dos saves;
- edição dos controles pelo launcher;
- links de Suporte e Discord (nenhum foi confirmado);
- interface em inglês.

## Arquivos

```
MaximoReX-0.3.0\           distribuição (gerada por launcher\empacotar.py na bancada)
  MaximoReX-Launcher.exe   janela própria (Win32 + WebView2)
  WebView2Loader.dll       carregador do WebView2 (SDK da Microsoft; licença em WebView2-LICENSE.txt)
  MaximoReX-Launcher (modo compatível).cmd   janela do Edge, sem WebView2
  ferramentas\             python, llvm-mingw (clang), cmake, ninja
  runtime\                 fonte da tag maximo-rex-base-3 + third_party, PNACH 16:9, entries.txt, manifesto.json
  launcher\
    launcher.py            entrada: servidor local (--nativo: chamado pelo exe; sem opção: modo compatível)
    nativo\                (só no Git) host.cpp, recursos, ícone e build_nativo.py do exe
    rexlauncher\           backend (só biblioteca padrão do Python)
    ambiente.py            caminhos da distribuição, hash da ISO
    preferencias.py        %LOCALAPPDATA%\MaximoReX\Launcher\launcher-settings.json
    iso.py                 verificação da ISO
    instalador.py          instalação: etapas, progresso, retomar, reparar, reinstalar
    instalacao.py          estado consolidado (ISO + instalação)
    configuracoes.py       leitura e escrita do rex-settings.ini
    execucao.py            abrir o jogo e registrar o log
    saves.py               Memory Card
    futuros.py             módulos ainda não implementados (o que mostrar e por quê)
    servidor.py            HTTP em 127.0.0.1 com token por sessão
  ui\                      index.html, css\, js\, assets\ (PNGs do kit, sem alteração)
  data\                    (fora do Git) preferências, logs, perfil do Edge
```
