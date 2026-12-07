# Killer Instinct no Xbox 360 / on the Xbox 360

Port para Xbox 360 feito por **Matherzin**, baseado no [UltraCombo](https://github.com/thefixinhixon/UltraCombo) (MIT).
Xbox 360 port by **Matherzin**, based on UltraCombo.

**Versão / Version:** 1.0. Detalhes técnicos / technical notes: [docs/STATUS.md](docs/STATUS.md).

## Português

Roda os fliperamas Killer Instinct (1994) e Killer Instinct 2 (1996) em um Xbox 360 desbloqueado (RGH/JTAG).

**Este projeto não tem jogo nenhum:** nem ROM, nem disco, nem código do jogo, nem no repositório nem no `.xex`. Você usa os
seus próprios arquivos. O `.xex` traduz o código MIPS do arquivo para PowerPC no próprio console, enquanto o jogo roda.

### O que você precisa

Dos seus próprios arquivos do MAME, na pasta do `.xex`:

```
KillerInstinct.xex
kinst.zip            Killer Instinct: boot ROM e ROMs de som
kinst\kinst.chd      Killer Instinct: disco
kinst2.zip           Killer Instinct 2: boot ROM e ROMs de som
kinst2\kinst2.chd    Killer Instinct 2: disco
```

Basta um dos dois jogos. Os arquivos são achados pelo CRC, seja qual for o nome dentro do zip.

### Controles

Analógico ou direcional movem. X, Y e RB são os socos (fraco, médio, forte). A, B e RT são os chutes. Start começa,
Back coloca crédito quando o jogo está com fichas.

Durante o jogo, **segure Start por meio segundo** (ou aperte Back, no jogo livre) para abrir o menu: continuar, escolher outro jogo,
sair e todas as opções.

### Opções

No menu de escolha, Y abre as opções: idioma (português, inglês, espanhol, italiano e francês; na primeira vez, o do console),
dificuldade, sangue, golpes finais, créditos, treino, filtro (bilinear nítido, pixels nítidos, bilinear comum, Catmull-Rom, Scale3x),
proporção, scanlines, FPS, botões, vibração, volume e início rápido. Ficam em `ki_opcoes.cfg`, ao lado do `.xex`. Na aba Controles cada golpe pode ir para qualquer botão. Na primeira vez que cada jogo abre, o port sobe o volume da própria máquina (aparece a tela VOLUME ADJUST por alguns segundos).

A máquina original só lê a dificuldade quando é ligada: trocá-la durante o jogo recomeça o jogo, já com o nível novo.

Com scanlines, deixe o console em **720p** (Configurações > Sistema > Configurações do console > Tela). Em 1080p o console estica
os 720p do port e as linhas ficam com espessuras alternadas.

O disco (`.chd`) inteiro vai para a memória em segundo plano, logo depois que o jogo abre, para as cargas antes das lutas não
esperarem o pendrive.

### Menu com imagem

Com os dois jogos na pasta, abre um menu em texto. Para um menu com imagem, gere um `ki_menu.bin` com `tools/make_menu.py imagem.jpg
ki_menu.bin` e ponha ao lado do `.xex`. A imagem é sua: ela não entra no repositório nem no `.xex`.

### Compilar

Não é preciso nenhum arquivo do jogo para compilar. Você precisa de Linux ou WSL com Git, Python 3, CMake e Ninja:

```bash
sudo apt install git python3 cmake ninja-build
```

1. Instale o [xsdk](https://github.com/xenosworks/xsdk) com o GCC dele (`powerpc-xsdk-elf`), como o `docs/GETTING_STARTED.md` do
   xsdk explica. Deixe as pastas `xsdk/` e `xsdk-gcc/` lado a lado, por exemplo em `$HOME`.
2. Baixe este repositório e compile. `XSDK_HOME` é a pasta que contém `xsdk/` e `xsdk-gcc/`:

```bash
git clone https://github.com/Matherzinho/ki360.git
XSDK_HOME="$HOME" ki360/build.sh
```

3. Copie `ki360/build/KillerInstinct.xex` para uma pasta do console, junto com os seus arquivos do jogo, e abra o `.xex`.

O resultado é `build/KillerInstinct.xex`. O script baixa o UltraCombo no commit de `patches/base-commit.txt` e aplica
`patches/ultracombo-xsdk.patch`. Nenhum dado de jogo entra na compilação.

### Por que não roda em 720p interno

O jogo desenha por software, em MIPS, em uma imagem de 320x240 na memória. Não há um chip 3D para pedir mais resolução, e
os gráficos são pré-renderizados nesse tamanho. Aumentar a resolução interna exigiria reescrever os desenhos do jogo e ter
arte maior. A saída é sempre 720p, ampliada pela GPU, sem detalhe novo: exatamente 3 vezes (960x720) em 4:3 com faixas pretas,
ou esticada para 1280x720.

### Testes

`tests/` roda a máquina e o tradutor em Linux big-endian, sob `qemu-ppc64`. O Xenia não serve para o tradutor: ele não deixa
um título escrever nas próprias páginas executáveis. O modo `verify` executa cada bloco traduzido e depois o interpretador
a partir do mesmo estado, e compara registradores e escritas.

## English

Runs the arcade games Killer Instinct (1994) and Killer Instinct 2 (1996) on a modded Xbox 360 (RGH/JTAG).

**This project contains no game:** no ROM, disk or game code, neither in the repository nor in the `.xex`. You supply your own
files. The `.xex` translates the MIPS code from them to PowerPC on the console itself, as the game runs.

### What you need

From your own MAME files, beside the `.xex`: `kinst.zip` and `kinst\kinst.chd` for Killer Instinct, `kinst2.zip` and
`kinst2\kinst2.chd` for Killer Instinct 2. One game is enough. Files are found by CRC, whatever they are called in the zip.

### Controls

Stick or D-pad to move. X, Y, RB punch (quick, medium, fierce). A, B, RT kick. Start begins, Back adds a credit when the game
takes coins.

In the game, **hold Start for half a second** (or press Back, in free play) for the menu: resume, choose another game, quit and all
the options.

### Options

In the choice of game, Y opens the options: language (Portuguese, English, Spanish, Italian and French; the console's at first),
difficulty, blood, finishing moves, credits, training, filter (sharp bilinear, sharp pixels, plain bilinear, Catmull-Rom, Scale3x),
aspect, scanlines, FPS, buttons, rumble, volume and quick start. They're kept in `ki_opcoes.cfg`, beside the `.xex`.

The original board reads its difficulty only when it's switched on: changing it in the game starts the game over at the new level.

With scanlines, set the console to **720p** (Settings > System > Console Settings > Display). At 1080p the console stretches the
port's 720p and the lines alternate in thickness.

The whole disk (`.chd`) goes into memory in the background just after the game opens, so the loads before a fight don't wait on
the USB stick.

### Picture menu

With both games in the folder, a text menu opens. For a picture menu, make a `ki_menu.bin` with `tools/make_menu.py image.jpg
ki_menu.bin` and put it beside the `.xex`. The picture is yours: it goes neither into the repository nor into the `.xex`.

### Building

No game file is needed to build. You need Linux or WSL with Git, Python 3, CMake and Ninja
(`sudo apt install git python3 cmake ninja-build`), and [xsdk](https://github.com/xenosworks/xsdk) with its GCC
(`powerpc-xsdk-elf`), built as xsdk's `docs/GETTING_STARTED.md` explains, with `xsdk/` and `xsdk-gcc/` side by side:

```bash
git clone https://github.com/Matherzinho/ki360.git
XSDK_HOME="$HOME" ki360/build.sh
```

Copy `ki360/build/KillerInstinct.xex` to a folder on the console with your game files, and open it.

The result is `build/KillerInstinct.xex`. The script fetches UltraCombo at the commit in `patches/base-commit.txt` and applies
`patches/ultracombo-xsdk.patch`. No game data goes into the build.

### Why there is no 720p internal resolution

The game draws in software, in MIPS, into a 320x240 image in memory. There is no 3D chip to ask for more pixels, and the art is
pre-rendered at that size. The output is always 720p, enlarged by the GPU with no new detail: exactly 3 times (960x720), 4:3 with
black bars, or stretched to 1280x720.

## Credits and licenses

ki360's own code: MIT (see `LICENSE`). UltraCombo, xsdk and libchdr are their authors', under their licenses. Parts of the
machine's behaviour come from MAME (BSD-3-Clause, by way of UltraCombo). Killer Instinct is a trademark of its owners; this
project has no connection with them.
