# Proporção 4:3/16:9 em tempo de execução

A build unificada usa o ELF original e troca a proporção durante o jogo, pelo menu F1 (Gráficos, linha "Proporção") ou por `--aspect-at QUADRO:4x3|16x9` em testes sem janela.

## Arquitetura

- **Toggles de host no recompilador:** onde o PNACH muda código, o `patches.txt` unificado traz `ENDEREÇO WORD host 0`; o recompilador gera `if (ps2::host_switch(0u))` em vez de duas traduções.
- **`patches.txt`, places:** 0 uma vez no boot; 1 a cada quadro; **2** só em 16:9, a cada vblank, guardando o valor anterior e restaurando-o ao voltar a 4:3; **3** correção ("fixup") de valores que o jogo copiou para a memória, com `(valor 16:9 << 32) | valor 4:3`. Só é trocado se o valor atual for exatamente o do outro modo. Aplicada nas transições, no boot e após `load_state`. Fixups: `0x313854` e `0x3080D0` (`scripts/maximo_aspect_fixups.txt`).
- **API (`ps2/system.hpp`):** `widescreen()`, `request_widescreen(bool)` (qualquer thread), `aspect_epoch()`, `aspect_switchable()` (há patch place 2 ou 3), `aspect_requested()` (pedido pendente). `Options::aspect_forced` é ligado por `--aspect`/`--widescreen`.

## Quando entra em vigor

O pedido é consumido na próxima borda de quadro depois de **Aplicar**. Com o menu aberto o jogo está pausado, então a troca vale ao voltar ao jogo. A janela (fora da tela cheia) mantém a altura e muda a largura; em tela cheia a apresentação faz pillarbox/letterbox. Cancelar (F1) descarta a escolha; Padrões volta a 4:3.

## Persistência e precedência

`rex-settings.ini` guarda `aspect = 4:3` ou `aspect = 16:9` (ausente = não definido). Precedência: linha de comando > rex-settings.ini > 4:3. O valor é lido antes de criar a janela, que já abre no formato certo (1280 ou 960 × 720). Em build de perfil fixo a chave é ignorada e a linha do menu fica desabilitada.

## Como compilar

```
fenix\build.ps1 -Perfil unificado -EstiloArmas [-Repo <pasta>] [-Nome <nome>]
fenix\run.ps1 -Perfil unificado
scripts\start_maximo.ps1 -Profile unified
```

`-EstiloArmas` reconfigura com `PS2_MAXIMO_STYLE_SWITCH=ON` e compila `ps2run ps2f1assets`.

## Limitações

- O HUD fica na área segura 4:3 centralizada, como no PNACH.
- O modo 50 Hz não tem o ajuste da proporção de pixel global, também como no PNACH.
- Um `patches.txt` unificado não serve para runtimes antigos (places 2 e 3 e `host` desconhecidos).
