# Boot do Maximo ReX

Decisão de projeto (24/11/2026): o Maximo ReX **não mostra** a tela de seleção de idioma nem a tela de seleção 50/60 Hz do jogo
original. Ele inicia sempre em **NTSC 60 Hz / 60 FPS**, no idioma configurado. 50 Hz não é oferecido como opção normal, e não há
opção de 30/60 FPS. A engenharia reversa e a validação estão em `ReverseEngineering\Boot\BOOT-IDIOMA-01.md`,
`ReverseEngineering\Video\VIDEO-60HZ-01.md`, `ReverseEngineering\Framerate\FRAMERATE-01.md` e
`ReverseEngineering\Boot\BOOT-IMPLEMENTACAO-02.md`.

## Fluxo

```
inicialização → carregar configuração (rex-settings.ini) → aplicar o idioma → [tela de idioma pulada]
→ configurar NTSC 60 Hz → [tela 50/60 Hz pulada] → aviso do cartão de memória → logos/título → menu principal
```

## Arquitetura

- `MaximoMain` (`0x00139920`) chama a tela de idioma (`0x00134FF0`) e depois a tela de modo de vídeo (`0x00134930`). Cada chamada tem
  um único chamador.
- `cmake/maximo-modern-boot.cmake` insere, numa **cópia privada** da unidade gerada, um hook na entrada de cada tela. O código
  original do jogo continua lá, e o ELF, o `patches.txt` e o recompilador não mudam.
- `host/maximo_boot.cpp` troca cada tela pelo que a escolha dela executa no jogo original. São chamadas de cauda, que voltam
  direto a `MaximoMain`:
  - **idioma**: `FontManager::SetLanguage(0x00345490, código)` (`0x00134790`). Ele grava o byte `0x003454A3`, a LanguageTable
    (`FontManager+0xFC/+0x100`) e o mapa de glifos.
  - **vídeo**: `Game_SetVideoMode(objeto, 2)` (`0x00135980`), o caminho do item "NTSC 60Hz". Ele roda `SetNtscGlobals` (`0x0018A990`:
    `0x003080B0 = 0`, 640×224, 60,0 Hz), o reset do GS e `SetGsCrt` modo 2 (`0x00189BC0`), as projeções 3D (`0x0019DA60`) e 2D
    (`0x00147160`) e o aviso ao som (`0x001AABA0`). Escrever só `0x003080B0` **não** basta.
- Ligado em toda build do Maximo ReX: `scripts/build_maximo.py` configura o nativo com `-DPS2_MAXIMO_MODERN_BOOT=ON`. A opção do
  CMake fica OFF para outros jogos.
- Framerate: nada é alterado. O jogo já apresenta uma imagem nova a cada vblank em 60 Hz, com dt = 1,0 (`0x00313958`, calculado
  por `0x0019D870`).

## Idioma e o launcher

O idioma vem, em ordem:

1. `PS2_MAXIMO_LANGUAGE` (variável de ambiente: `english`…`italian` ou `1`–`5`);
2. a linha `language = …` do `rex-settings.ini`;
3. **inglês**, quando nenhuma das duas existe.

| `language =` | Código do jogo |
|---|---|
| `english` | 1 |
| `french` | 2 |
| `spanish` | 3 |
| `german` | 4 |
| `italian` | 5 |

**Contrato para o futuro launcher:** antes de iniciar o jogo, ele grava ou altera **só** a linha `language = …` no
`rex-settings.ini`. O arquivo fica na pasta do cartão de memória do runner: com `fenix\run.ps1`,
`C:\MaximoRex-Fenix\saves\<perfil>\rex-settings.ini`. Se `--quick-dir` for passado, fica nessa pasta; sem cartão, na `--game-dir`,
e sem ela na pasta do executável. O formato é `chave = valor`, uma por linha, e as outras linhas devem ser preservadas.

- O runner lê o idioma uma vez, ao abrir. Ele vale para a próxima partida e não muda durante o jogo.
- Um valor desconhecido descarta só essa linha (log `[settings] …: ignored invalid setting`), e o jogo fica em inglês. Use só as
  cinco palavras acima, em minúsculas.
- O menu F1 preserva a linha ao salvar outras preferências. Não há opção de idioma no F1 nesta etapa.
- Hoje a leitura do ini é feita pelo runner com janela (`host/window.cpp`). Nos testes sem janela, use `PS2_MAXIMO_LANGUAGE`.

## Diagnóstico (não é opção do jogador)

- `PS2_MAXIMO_MODERN_BOOT=0` traz as telas originais de volta na mesma build, para comparar com o boot original.
- `fenix\build.ps1 … -BootOriginal` gera uma build de referência sem o hook.
- O log mostra `[boot] language screen skipped: SetLanguage(N)` e
  `[boot] video mode screen skipped: SetVideoMode(00313770, NTSC 60 Hz)`.

## Observações

- O cenário `boot-4x3` do `fenix\validate.py` foi escrito para o boot original (ele aperta cruz na tela 50/60 Hz e escolhe PAL).
  Com o boot do Maximo ReX, os quadros desse cenário mudam: as telas não existem mais. Os cenários de estado (`movimento-*`,
  `checkpoint-*`, `gpu4x-4x3`) não passam pelo boot e continuam valendo.
- Saves antigos: o modo de vídeo não é gravado no cartão, então o jogo continua em NTSC 60 Hz depois de carregar um save.
