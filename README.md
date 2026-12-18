# wasd_analog — WASD e teclas analógicas no VODKA (Akko TAC75 HE)

Mod nativo para o [VODKA](https://github.com/skuza-oss/vodka) (Xbox Series compatibility
layer para Windows) que dá **controle de pressão analógica** às teclas do teclado
magnético **Akko TAC75 HE**, mantendo as teclas de botão como **somente botão**
(digitais).

Inspirado no protocolo do [HallJoy](https://github.com/PashOK7/HallJoy) (leitura do
stream analógico RongYuan), mas integrado ao mapeamento do próprio VODKA — então o
contexto (a pé / dirigindo / aeronave / menus) continua sendo decidido pelo VODKA.

## O que é analógico e o que é botão

Analógico (ganha pressão 0–100% automaticamente):

- `MoveUp`, `MoveDown`, `MoveLeft`, `MoveRight` — stick esquerdo; dirigindo,
  W/S viram acelerador/freio (RT/LT) e A/D o volante (X).
- `LookUp`, `LookDown`, `LookLeft`, `LookRight` — stick direito (câmera/look).
- `LT`, `RT` — gatilhos (quando ligados a teclas do teclado; Mouse1/Mouse2
  continuam como estão).
- `AircraftPitchForward`, `AircraftPitchBack` — pitch na aeronave.

Botão (continua digital, no ponto de atuação normal do teclado): `A`, `B`, `X`,
`Y`, `LB`, `RB`, `LS`, `RS`, `Menu`, `View`, `Dpad*`, `Sprint`, `Focus`, etc.
Shift/Ctrl/Alt também ficam digitais (modificadores/botões).

Ou seja: basta trocar o bind no **F10 → Controls** (ou editar o `bindings.ini`).
Qualquer tecla que você colocar em um controle analógico passa a ter pressão;
qualquer tecla em um botão continua só botão. O mod relê o `bindings.ini` a cada
0,5 s, então mudanças no F10 valem na hora.

## Instalação

1. Baixe `wasd_analog.dll` (deste repositório ou da aba **Releases**).
2. Copie para a pasta `mods` ao lado do `vodka.exe`
   (ex.: `E:\Games\Vodka\mods\wasd_analog.dll`). Crie a pasta se não existir.
3. Inicie o jogo pelo VODKA normalmente. O VODKA carrega todos os `.dll`/`.asi`
   da pasta `mods` (não desative "Native Mods" no launcher).

Para desinstalar, apague o DLL da pasta `mods` e reinicie o VODKA.

Requisitos: VODKA 0.7.x (testado no 0.7.3), Windows x64, teclado Akko TAC75 HE
(VID `3151` / PID `502D`, board RongYuan `2782`). Não use junto com o HallJoy.

## Como funciona

- Lê o stream de profundidade do teclado direto via HID (VID `3151` / PID `502D`,
  board `2782`) com os mesmos comandos de feature report do driver/HallJoy
  (`0x1b 1` liga o stream, `0x1b 0` desliga ao sair).
- Consulta a tabela de atribuições do teclado (`0x8a`, 128 slots) para saber
  qual tecla física está em cada slot — funciona mesmo com remap no Akko Cloud Driver.
- Sensor satura em raw **700** = 100%. O toque só é confirmado depois de 3 amostras
  seguidas acima do limiar (evita bounce de contato na interface).
- Hook na IAT do `GetAsyncKeyState` do `vodka.exe`: qualquer toque já conta como
  tecla pressionada para o VODKA **somente** nas teclas ligadas a controles
  analógicos; teclas de botão não são afetadas.
- Hook na entrada `0xb0` (`gamepad_state`) da vtable `READING` do módulo `gameinput`
  do VODKA (localizada por padrão no binário, sem endereço fixo): multiplica cada
  eixo/gatilho gerado pelo VODKA pela pressão da tecla correspondente e zera o
  resto digital nos ~20 ms seguintes à soltura (evita pulso em força total ao soltar).
- Lê o `bindings.ini` que o VODKA usa (`LARP_MNK_BINDINGS` ou pasta do `vodka.exe`)
  e relê a cada 0,5 s.

## Diagnóstico

O mod grava `wasd_analog.log` na pasta `mods`. Ao carregar no VODKA deve aparecer:

```
[wasd_analog] carregado
[wasd_analog] GetAsyncKeyState hook ok (1)
[wasd_analog] vtable ok (gamepad_state em 0x...)
[wasd_analog] bindings ok: E:\...\bindings.ini
[wasd_analog] analog keys: MoveLeft=41 MoveRight=44 MoveDown=53 MoveUp=57 LookLeft=4A LookRight=4C LookDown=4B LookUp=49
[wasd_analog] hid ok: board=2782 stream=on
```

`analog keys` lista os VKs (hex) das teclas reconhecidas como analógicas.

- Se `hid ok` não aparecer, feche o Akko Cloud Driver / abas do driver web e reinicie
  o jogo (outro programa pode estar segurando o controle do teclado).
- Se aparecer `vtable READING nao encontrada` após uma atualização do VODKA, o padrão
  da vtable mudou — é preciso revisar `PatchVtable` no `wasd_analog.cpp`.

## Compilar

```bat
set ZIG_EXE=C:\caminho\para\zig.exe
build.bat
```

O `build.bat` compila `wasd_analog.dll` com Zig (`x86_64-windows-gnu`), sem
dependências de runtime. Opcionalmente defina `VODKA_MODS` para copiar o DLL
direto para a pasta `mods`.

## Limitações

- Em layouts de controle remapeados manualmente (Southpaw etc.), o W/S pode não ser
  reconhecido como gatilho; nos layouts padrão funciona.
- A detecção da vtable foi feita para o VODKA 0.7.3; versões novas podem exigir ajuste.
- O teclado alvo é o TAC75 HE (board 2782). Outros modelos RongYuan com o mesmo
  protocolo podem funcionar ajustando `kBoardTac75` em `wasd_analog.cpp`.

## Créditos e licença

- [VODKA](https://github.com/skuza-oss/vodka) — mapeamento de teclado/gamepad e
  ponto de injeção (`gameinput`); GPL-3.0-or-later.
- [HallJoy](https://github.com/PashOK7/HallJoy) — referência do protocolo RongYuan
  do TAC75 HE; AGPL-3.0.
- Este mod é distribuído sob **GPL-3.0-or-later** (veja `LICENSE`). Sem vínculo
  oficial com VODKA, HallJoy ou Akko.
