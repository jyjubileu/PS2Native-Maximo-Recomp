# Maximo ReX Launcher: ReX Native (v0.9.0, experimental)

Launcher do Maximo ReX com o visual aprovado (kit V1 da Duda). Instala o jogo a partir da **sua** ISO PAL
(SLES_517.59): a fonte da MaximoRex Plus (base nova do PS2Native com o renderizador do PCSX2) é compilada nesta máquina. A distribuição não contém a ISO, arquivos extraídos do disco
nem gravações de memória do jogo.

## Requisitos

Windows 10/11 64 bits com placa de vídeo com OpenGL 3.3 (qualquer uma dos últimos 15 anos) e
~1,5 GB livres (1 GB do programa + ~130 MB do jogo instalado + margem). Não precisa instalar Python, Git, compilador nem
SDK. Não usa o WebView2 nem servidor HTTP: a janela é desenhada pelo próprio
launcher (C++, SDL3, RmlUi), que conversa com o backend em Python por pipes privados.

**Internet na primeira instalação:** o launcher baixa o llvm-mingw 20260908 e o CMake 4.4.4 das páginas oficiais no GitHub
(~234 MiB, mais ~890 MB descompactados). Cada arquivo é conferido pelo tamanho e pelo SHA-256 antes de ser extraído.
O download pode ser cancelado e retomado. Depois disso, o launcher não precisa mais de internet.
As ferramentas ficam em `ferramentas\` e não podem ser apagadas, porque o jogo usa o clang para compilar código na primeira
vez que precisa dele.

## Como abrir

Dê dois cliques em **`MaximoReX-Native.exe`** na pasta da distribuição. A janela é própria: barra de título do kit,
minimizar, maximizar/restaurar, fechar, arrastar e redimensionar, sem abrir o navegador. A instalação é portátil: o jogo
fica em `jogo\` e as preferências e logs do launcher em `dados\`, as duas ao lado do `MaximoReX-Native.exe`. A ISO
precisa continuar acessível enquanto o jogo roda.

**Idioma do launcher:** seletor com o globo no rodapé (Português (Brasil), English, Español, Français, Deutsch, Italiano).
Na primeira abertura vale o idioma do Windows (inglês se não for um desses). A escolha fica em `dados\launcher-settings.json`
e não muda o idioma do jogo (Configurações → Idioma do jogo, gravado no `rex-settings.ini`).

**Controle:** direcional ou analógico esquerdo movem a seleção, A confirma, B volta, LB/RB trocam de aba. O controle pode
ser conectado com o launcher aberto. Com o jogo aberto, o launcher não responde ao controle. Teclado (setas, Tab, Enter,
Esc) e mouse funcionam ao mesmo tempo.

## RecompLauncher (opcional)

O jogo também pode ser instalado e aberto pelo [RecompLauncher](https://recomplauncher.com/game/ps2native-maximo-recomp): ele lê o
`recomplauncher.json`, pede a sua ISO, compila, mostra as opções na página do jogo e o botão Play abre o jogo direto. Usa a mesma
pasta `jogo\`, com os mesmos saves e opções. Sem o RecompLauncher nada muda: abra o `MaximoReX-Native.exe`.

Os dois modos sem janela que ele usa (o código de saída diz se deu certo):

```
MaximoReX-Native.exe --prepare --game="<ISO>"     instala ou atualiza, com linhas "progress 0.4 texto"
MaximoReX-Native.exe --play --game="<ISO>"        abre o jogo instalado e espera ele fechar
```

## Gráficos novos: como ligar

O jogo abre em 16:9 e com o dobro da resolução. A **Iluminação dinâmica** vem desligada, porque pesa mais na placa de vídeo.
Ligue em **Gráficos**, no launcher, ou com **F1** durante o jogo. Ela traz a luz das lâmpadas, as sombras, a névoa, as partículas,
a luz rebatida, o reflexo na água e a profundidade de campo. Cada um tem a sua barra, e 0% desliga. Se o jogo ficar lento,
diminua primeiro a resolução interna.

## Itens do primeiro Maximo (opcional)

Baús e inimigos passam a deixar os encantamentos de *Maximo: Ghosts to Glory* para a primeira espada: fogo, gelo, sol e Armagedom. Os modelos, os
sons e as partículas vêm do **seu** disco: o MaximoRex não traz nada dele.

1. Tenha a ISO do disco europeu de *Maximo: Ghosts to Glory* (SLES_507.03). Outras versões são recusadas.
2. Com o jogo fechado, na página **Mods**, em **Itens do primeiro Maximo**, clique em **Importar…** e aponte a ISO. Leva alguns segundos.
3. O botão vira uma chave, já ligada. A ISO não é mais usada: os arquivos (~2 MB) ficam em `jogo\saves\encantamentos\`. Não os distribua.

## Tradução do jogo (opcional)

O português é o sexto idioma do jogo e vem da tradução feita por fãs, no formato `.xdelta`. O launcher a instala. Ele não vem com nenhuma e não baixa nenhuma: pegue o arquivo no
site dos tradutores. A tradução precisa ser para o disco europeu (SLES_517.59).

1. Instale o jogo normalmente, com a sua ISO original.
2. Na página **Jogar**, em **4. Tradução (opcional)**, clique em **Escolher tradução…** e aponte o arquivo `.xdelta`.
3. Espere terminar e clique em **JOGAR**. O idioma do jogo já fica em **Português (Brasil)**.

Para trocar, use **Idioma do jogo**: os outros cinco, inclusive o espanhol, continuam no disco original.

A sua ISO não é alterada: a cópia traduzida fica em `jogo\traducao\` e ocupa ~1,2 GB a mais. **Remover tradução** volta ao jogo original.
Os saves são os mesmos nos dois casos. Traduções que mudam o código do jogo são recusadas, com um aviso.

## Música

Ponha as suas músicas na pasta `Musica`, ao lado do `MaximoReX-Native.exe`: mp3, m4a, wma, flac ou wav. O launcher toca
todas em ordem alfabética e recomeça; não precisa reabrir. O botão **Música**, no rodapé, liga e desliga (com a pasta vazia,
ele abre a pasta). A música para com o jogo aberto ou a janela minimizada. O launcher não vem com nenhuma música.

## Artes da tela inicial

Troque os PNGs da pasta `imagens`, ao lado do `MaximoReX-Native.exe`, por outros com o mesmo nome e reabra o launcher (ou
aperte F5). Os tamanhos estão no `LEIA-ME.txt` da pasta. Guarde uma cópia dos originais.

## Instalar

Página **Jogar**:
1. **ISO:** Procurar… → a ISO é conferida (ISO 9660, SLES_517.59, SHA-256 do dump de referência). ISO modificada é recusada.
2. **Pasta de instalação:** fixa, `jogo\` ao lado do `MaximoReX-Native.exe` (a pasta do programa precisa permitir gravação;
   evite Arquivos de Programas). Espaços e acentos funcionam.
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
| Configurações | As mesmas opções do F1 do jogo, gravadas no `<pasta>\saves\rex-settings.ini`. Só aceita valores do runtime. Backup do original em `rex-settings.ini.launcher-bak`. Fica bloqueado com o jogo aberto e antes da instalação. |
| Controles | Câmera, controle, teclado e mouse, com as teclas remapeáveis. |
| Mods | Menu de debug, HUD da espada, inimigos aleatórios e itens do primeiro Maximo (depois de importar), as mesmas opções da aba Mods das OPTIONS do jogo. |
| Saves | Mostra o Memory Card (`<pasta>\saves\maximo.ps2`) e abre a pasta. |
| Suporte | Ko-fi e LivePix (abrem o navegador) |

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
- troca da pasta dos saves.

## Arquivos

```
MaximoRex Plus\           distribuição (gerada por launcher\empacotar.py --host nativo na bancada)
  MaximoReX-Native.exe     janela própria (C++17, SDL3, RmlUi, FreeType; OpenGL 3.3)
  SDL3.dll                 SDL 3.4 (licenças em licencas\)
  recomplauncher.json      como o RecompLauncher instala, configura e abre o jogo
  imagens\                 artes da tela inicial, que você pode trocar
  licencas\                MaximoRex (GPL-3.0-or-later), SDL3, RmlUi, FreeType e as demais
  ferramentas\             python, llvm-mingw (clang), cmake, ninja
  runtime\                 fonte da MaximoRex Plus (GPL-3.0-or-later, LICENSE e NOTICE.txt em runtime\fonte) + third_party, PNACH 16:9, entries.txt, manifesto.json
  launcher\
    launcher.py            entrada do backend (--ipc: chamado pelo MaximoReX-Native.exe, pedidos JSON por stdin/stdout)
    ui-rml\                tela em RML/RCSS; idiomas\ com os textos dos 6 idiomas (JSON)
    ui\assets\             PNGs do kit (sem alteração)
    rexlauncher\           backend (só biblioteca padrão do Python): ISO, instalador, configurações, execução, saves
```
