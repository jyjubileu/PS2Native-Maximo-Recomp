# HUD ancorada em 16:9

Em 16:9 o Maximo ReX coloca a HUD de jogo nas **bordas reais da tela**. Emblema e barras ficam na borda esquerda e os contadores
(com os dígitos) na direita, com o mesmo tamanho da HUD original. Em 4:3 nada muda. A HUD vem ligada em toda build do Maximo
ReX: `scripts/build_maximo.py` configura o nativo com `-DPS2_MAXIMO_HUD_ANCHOR=ON`, e a opção do CMake fica OFF para outros jogos.
Engenharia reversa e validação estão em `ReverseEngineering\HUD\HUD-INVESTIGACAO-01/02/04.md` e
`ReverseEngineering\HUD\HUD-IMPLEMENTACAO-05.md`; a integração, em `ReverseEngineering\Integracao\`.

## Como funciona

- O patch 16:9 mantém a HUD no tamanho 4:3, escalando a matriz de vista da HUD (`0x00345450` = 0,75). Sozinho, isso deixa a HUD
  centralizada na área 4:3.
- `cmake/maximo-hud-anchor.cmake` insere, numa **cópia privada** da unidade gerada de `Interface::Render` (`0x00146D00`), duas
  chamadas a `maximo::hud::anchor_point`:
  - em `0x00146F00`, logo antes de a raiz da cena da HUD ser renderizada;
  - em `0x00146F28`, onde os caminhos com e sem render se reencontram.
- `host/maximo_hud.cpp`:
  - antes do render, soma ±10,94 unidades (≈80 px) à translação X da matriz de mundo (`node+0x70`) de cada nó das subárvores dos
    widgets ancorados: subclasses de SceneNode incluídas, dígitos e partes das barras incluídos, e no HudFx também o nó do emblema;
  - depois do render, devolve todos os valores.
  - `SceneNode::Render` copia as matrizes para a lista de render, por isso o deslocamento só existe nesse intervalo, e nada se
    acumula entre quadros.
  - Não chama código do jogo e não gera DMA extra.
- Atua só com `ps2::widescreen()` e com a escala da HUD em 0,75. Por isso acompanha a troca 4:3 ↔ 16:9 do menu F1 em tempo de
  execução.
- Configuração central em `host/maximo_hud.hpp` (`kLayout`: escala 0,75; esquerda −1; direita +1; centro 0), pensada para uma
  futura API de mods de HUD.

## Diagnóstico (não é opção do jogador)

- `PS2_MAXIMO_HUD_ANCHOR=0`: HUD centralizada como na `fenix/aspecto-f1` (o mesmo código, sem deslocar).
- `PS2_MAXIMO_HUD_TRACE=1`: uma linha por quadro com widgets, nós movidos, compartilhados e restaurados. Com `=2`, a lista de
  nós no primeiro quadro.
- `fenix\build.ps1 … -HudCentralizada`: build de referência sem o hook.

## Validação de referência

As referências 16:9 do `fenix\validate.py` (`rex-movimento-16x9`, `rex-checkpoint-16x9`) foram gravadas com a HUD ancorada:
- esquerda e direita ancoradas;
- barras e dígitos acompanhando;
- pausa e menus sem deslocamento.

As referências 4:3 são as originais.
