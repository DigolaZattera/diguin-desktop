# Diguin Desktop 2

Barra de menus, Dock, Spotlight e Launchpad para o Windows 10/11, com vidro de verdade
(desfoque feito pelo compositor do Windows, na placa de vídeo) e animações — em **um único
executável de ~1 MB**, sem instalador, sem serviço, sem driver e sem runtime (.NET, Electron,
WebView… nada).

## Como usar

1. Baixe o `Diguin.exe` da [última versão](https://github.com/DigolaZattera/diguin-desktop/releases/latest) e abra.
   O programa não tem assinatura digital paga, então o Windows pode mostrar "O Windows protegeu o
   computador": *Mais informações* › *Executar assim mesmo*.
2. Na tela de boas-vindas, escolha as opções e clique em **Começar**.

O que o "Começar" faz (e só ele — "Agora não" fecha sem mexer em nada):

| Passo | Onde |
|---|---|
| Copia o programa | `%LOCALAPPDATA%\Programs\Diguin Desktop 2\Diguin.exe` |
| Cria o atalho no menu Iniciar | "Diguin Desktop 2" |
| Aparece em *Aplicativos instalados* | para desinstalar pelo Windows |
| Inicia com o Windows (se marcado) | `HKCU\…\Run\DiguinDesktop2` |
| Fecha o Diguin antigo e tira ele da inicialização (se marcado) | o comando antigo fica guardado para desfazer |
| Oculta a barra de tarefas do Windows (se marcado) | volta sozinha quando o Diguin fecha |

As preferências ficam em `%LOCALAPPDATA%\Diguin2\config.ini`.

## Atualizações

Pouco depois de abrir, e a cada seis horas, o Diguin pergunta ao GitHub qual é a última versão. Se houver uma
mais nova, avisa na tela uma vez e mostra **Atualizar para…** no menu do logo e em *Preferências › Sobre*.
Nada é baixado nem trocado sem clicar. O arquivo só é usado se o tamanho, o SHA‑256 e o número da versão
baterem com os publicados. As preferências continuam. Dá para desligar a procura em *Preferências › Sobre*.

A versão de antes fica guardada: *Preferências › Sobre › Voltar*. Se a nova fechar logo depois de abrir, o próprio
Diguin oferece a volta.

## Deu problema?

*Preferências › Sobre › Relatar um problema* cria um arquivo de texto na Área de Trabalho com a versão do Windows,
as telas, a placa de vídeo, as preferências e o registro do Diguin (que cita apps abertos). O nome do usuário é
retirado e nada é enviado sozinho.

## O que tem

**Barra de menus** (topo, em todos os monitores)
- Menu do logo: Sobre, Preferências, bloquear, suspender, reiniciar, desligar.
- App em uso e título da janela; mídia em reprodução (clique para pausar).
- CPU e memória, ícones da bandeja do Windows (clicáveis, com os menus dos próprios apps).
- Central de Controle: Wi‑Fi, Bluetooth, modo escuro, "não dormir", volume e saída de som,
  captura de tela e, em notebooks, brilho e bateria.
- Relógio com calendário.
- Botão direito na barra: escolhe o que aparece nela.

**Dock** (embaixo, em todos os monitores)
- Apps fixados e abertos, ampliação ao passar o mouse, indicador de app aberto, "pulo" ao abrir.
- Clique: abre / traz para a frente / minimiza. Botão direito: janelas, fixar, fechar.
- Arraste para reordenar. Lixeira e Launchpad nas pontas.
- Três modos: sempre visível (as janelas maximizadas param acima dele), **inteligente**
  (some quando uma janela encosta — é o padrão) e sempre oculto. O mouse na borda de baixo traz de volta.

**Spotlight** — `Alt + Espaço` ou um toque na tecla `Windows`
- Apps, janelas abertas, arquivos e pastas (índice do Windows), contas (`2*(3+4)`, `15% de 80`),
  pesquisa na web e comandos: desligar, reiniciar, bloquear, suspender, esvaziar a Lixeira,
  modo claro/escuro, configurações do Windows…
- Segurar a tecla Windows um instante abre o menu Iniciar normal.

**Launchpad** — grade de todos os apps em tela cheia, com busca e páginas.

**Animação das janelas** — ao abrir, a janela sai pequena do ícone no Dock e expande; ao minimizar, encolhe
por igual até o ícone; ao fechar, encolhe para dentro da tela e some. Expandir e voltar ao tamanho normal
também animam, sem deformar. Vale também para apps com moldura
própria (League of Legends). Nada roda em tela cheia. Liga e desliga em Preferências › Aparência.
Vale também para programas abertos como administrador (Gerenciador de Tarefas). Para animar o fechamento por
atalho ou menu, fica guardada uma foto recente da janela em uso, só na memória, nunca em disco.

**Cursores** — conjunto próprio (17 ponteiros, inclusive os animados), desenhado em vetor pelo app nos
tamanhos de 32 a 128 px, com os detalhes na cor de destaque. Liga e desliga em Preferências › Aparência;
os cursores de antes ficam guardados e voltam ao desligar ou desinstalar.

**Preferências** — tema claro/escuro/automático, cor de destaque, intensidade do vidro,
reduzir movimento/transparência, altura da barra, tamanho e ampliação do Dock, atalhos.

## Leve de verdade

Medido nesta máquina (build de release, barra + Dock + bandeja):

- **CPU parado: 0%.** Nada é redesenhado em laço: o programa dorme até algo mudar.
- **Memória: ~55 MB** reservados pelo processo; a parte de fato ocupando a RAM cai para
  menos de 10 MB alguns segundos depois de abrir, quando ele assenta. Em uso (Spotlight, Launchpad,
  abrir apps) o Windows carrega componentes dele dentro do processo: conte com uns 110 MB.
- O desfoque e as animações rodam no compositor do Windows (DWM), não no processo.
- Com jogo ou vídeo em tela cheia, a barra e o Dock daquele monitor saem do caminho e, enquanto
  ele estiver em foco, os atalhos globais (Alt + Espaço e a tecla Windows) ficam desligados.

## Redes de segurança

- A barra de tarefas do Windows **sempre volta**: ao sair, ao desligar o PC e, se o Diguin
  travar, por um processo vigia adormecido (que também o reabre uma vez).
- O estado original da barra é gravado *antes* de qualquer mudança.
- Travamentos ficam registrados em `%LOCALAPPDATA%\Diguin2\travamentos.log`.
- A tecla Windows nunca é "engolida": o programa só observa.
- Nada roda como administrador.

## Voltar atrás

- **Encerrar**: menu do logo › Encerrar, ou `Diguin.exe --quit`.
- **Diguin antigo**: Preferências › Sobre › *Diguin Desktop antigo*. **Remover** manda o programa para a Lixeira (o papel de
  parede fica); **Reativar** faz ele voltar a abrir com o Windows.
- **Desinstalar**: Preferências › Sobre, ou *Configurações › Aplicativos › Aplicativos instalados*.
  Apaga só a pasta do programa (e as preferências, se você pedir).

## Linha de comando

```
Diguin.exe               abre (ou mostra as Preferências, se já estiver aberto)
Diguin.exe --spotlight   abre o Spotlight        --launchpad   abre o Launchpad
Diguin.exe --prefs       abre as Preferências    --quit        encerra
Diguin.exe --update      troca a cópia instalada por este executável e reabre
Diguin.exe --uninstall   desinstala
Diguin.exe --quiet       na primeira vez, as boas-vindas aparecem sem tomar o foco da janela em uso
Diguin.exe --dev         modo de teste: não toca na barra do Windows, nos atalhos nem na instalação
```

## Compilar

Precisa do *Visual Studio Build Tools 2022* (C++ para desktop) e do *Windows 11 SDK*.

```
build.cmd            compilação rápida  ->  build\dev\Diguin.exe
build.cmd release    otimizada (LTCG)   ->  dist\Diguin.exe
```

Depois de mudar o código: `build.cmd release` e `dist\Diguin.exe --update`.

## Lançar uma versão nova

```
publicar.cmd 2.1.1 "O que mudou" "Outra coisa que mudou"
```

O script troca o número da versão, anota as novidades em `NOVIDADES.md`, compila para conferir e envia a
etiqueta `v2.1.1`. O GitHub Actions compila de novo e publica o `Diguin.exe` nas Releases, de onde o
atualizador de todo mundo o encontra.

## Como é feito

C++20 com C++/WinRT. As janelas não têm bitmap de redirecionamento: cada uma hospeda uma
árvore do **Windows.UI.Composition**, e o conteúdo (texto, ícones) é desenhado com
Direct2D/DirectWrite só quando muda. O vidro é um `BackdropBrush` do compositor com
desfoque, saturação, tinta e ruído; sombras, brilhos e animações também são do compositor.

| Arquivo | Papel |
|---|---|
| `gfx.*` | dispositivo, compositor, materiais de vidro, texto, ícones |
| `ui.*`, `ui_widgets.cpp` | janelas, interface em modo imediato, painéis, menus |
| `bar.*`, `dock.*` | barra de menus e Dock |
| `spotlight.*`, `launchpad.*`, `panels.*`, `prefs.*` | busca, grade de apps, Central de Controle/calendário, Preferências |
| `wins.*`, `apps.*`, `sys.*`, `tray.*` | janelas abertas, catálogo de apps, som/rede/energia, bandeja |
| `winanim.*` | animação das janelas dos outros apps |
| `cursors.*` | desenho, arquivos `.cur`/`.ani` e troca dos cursores |
| `update.*`, `version.h` | procura, download e troca de versões |
| `report.*` | arquivo de "Relatar um problema" |
| `shell.*` | barra do Windows, atalhos, vigia, instalação |
| `main.cpp` | entrada, instância única, comandos |
