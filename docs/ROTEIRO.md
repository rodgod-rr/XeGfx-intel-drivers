# Roteiro de investigação — Dell G15 5530 (`8086:a78b`)

Proposta de 16/12/2026. As etapas 0 e 1 estão prontas no ramo `g15-pendrive`; nada foi instalado nem ligado ainda. Cada etapa tem um critério de saída; as etapas 3 e 4 decidem se o projeto continua.

## 0. Isolar: só funciona pelo pendrive

O teste usa o mesmo macOS do dia a dia (26.7.3, 25G342). Não use `package/install.sh`: ele retira os drivers da Apple e desliga o AMFI.

- **Casamento:** os quatro kexts só casam com `IOPCIPrimaryMatch 0xffff8086`. A EFI do pendrive põe esse `device-id` falso na UHD; o driver lê o ID real (`A78B`) no espaço PCI. No boot normal nenhum deles casa com a placa. Em 16/12, logo após o `instalar` num boot normal com a coleção já contendo o XeGfx, três apareceram carregados (estágio 0, sem tocar na GPU), junto com os da HighPoint: provável carga em lote do macOS quando a coleção muda; a confirmar no próximo boot normal. Segunda trava: sem `xegfxboot=1`, tela e AGDC recusam iniciar.
- **Separado da RTX:** plugin `NVMTLDriverXe`, pasta `/Library/GPUBundles/nvmtl-xe`, lista e caches próprios. No pendrive a RTX fica sem driver (`-nvoff`).
- **O que é compartilhado:** a coleção auxiliar de kexts. O instalador guarda a anterior, confere que nenhum kext do dia a dia sumiu e desfaz se algo falhar. `NMXGPU`/`NMXAccel` (porte de 08/12) saem, porque usam a mesma classe, e voltam com `voltar`.
- **AMFI:** continua ligado; tudo é assinado com a CA do G15.

## 1. Compilar (sem reiniciar) — feito em 16/12

| Fonte | Revisão |
|---|---|
| drm-kmod | `c16de0f` |
| freebsd-src | `d2145e9` |
| Mesa / libdrm | `bffd919` / `b97cbde` + patches de `package/patches` |
| open-gpu-kernel-modules | `615.78.08` |
| SDK | 15.4 |

`g15/compilar/fontes.sh`, `build/*.sh`, `g15/compilar/mesa.sh` e `g15/empacotar.sh`. Resultado: 424/424 fontes do driver, 0 arquivo só GPL, checagens de link ok; a Mesa reconhece a `8086:a78b` numa GPU simulada.

O `mesa-on-bffd919.patch` do pacote não traz o arquivo novo `drm_shim_darwin.c`; o `fontes.sh` o tira de `userland/patches`.

## 2. Primeiro boot

1. `g15/instalar.sh ensaio`, depois `instalar`.
2. Reiniciar **sem** o pendrive e conferir o uso normal (UHD, RTX, brilho, áudio).
3. `g15/pendrive.sh formatar` e `preparar`; F12 → pendrive, modo manual: estágios 1 a 6, um por vez (`g15/estagios.sh N`).
4. `g15/pendrive.sh nativo` e novo boot pelo pendrive.

Logs em `/Library/XeGfx-G15/logs`. Não rodar `spindump` nem `stackshot`: houve dois panics.

Para voltar: ligar sem o pendrive. Para tirar tudo: `g15/instalar.sh voltar`, que também roda no Recovery e no modo seguro.

Pronto quando: três boots nativos seguidos têm `CONFIRMADO` no `guarda.log`, sem `GPU HANG`, `wedged` ou `resetting`.

## 3. O hang da #239 acontece aqui? (decide)

É a melhor razão para este projeto existir: outro driver, mesmo hardware. O gupaixao relatou cerca de 6 horas sem hang, mas não publicou o resultado do reprodutor no XeGfx.

- Uma rodada de 10 minutos com `package/tools/repro-vision.swift` (`--paralelo 8 --segundos 600`).
- Se passar, duas cópias ao mesmo tempo, o gatilho mais rápido que ele achou (30 a 126 s no driver da Apple).
- Conferir que o trabalho foi mesmo para a iGPU e olhar `debug.xegfx_log`: o reprodutor só para com `.gpuRestart` da Apple, que o XeGfx não grava.

Se travar igual, a causa não está só no driver da Apple, e o registro de erro do i915 vira dado útil para a #239. Se não travar, seguir.

## 4. Consumo em repouso (decide)

O código de tela do i915 fica desligado, então é provável que ninguém cuide de PSR, DC5/DC6 e CDCLK. Medir, não supor.

- Tela acesa e parada, 5 minutos: potência do pacote, RC6 e PC10, contra o sistema diário na mesma condição.
- Medir também a RTX: com `-nvoff` ela fica sem driver e pode não desligar.

Se o consumo ficar muito acima do diário e a causa for a tela, o uso em bateria depende de ligar o código de tela do i915, que é trabalho grande.

**Medido em 17/12 (v0.1.0-22, tela acesa e parada, apps fechados, `parado.sh`):** RC6 ate 99,9%, UHD 0,0 W, 0 quadros/s, mas PC2 80 a 91% e PC3+ 0 em todas. Pacote: 10,1 W; sem Bluetooth 8,0 a 9,2; sem o pendrive 7,9; sem o pendrive e na bateria 7,5. WEX em 22/11, na bateria, RTX cortada, sem receptor USB: 1,2 a 1,4 W, PC8 ~78%.

Suspeitos que restam: (a) tela: sem o i915 ninguem programa os watermarks acima do que o firmware deixou, nem PSR; o XeGfxIntelFB agora publica `XeFBPlaneWM`, `XeFBCursorWM` e `XeFBPower` (so leitura). Bit 31 ligado so no primeiro valor de `XeFBPlaneWM` sustenta a suspeita; (b) RTX: neste boot a energia dela nao e cortada (GOFF 0). Teste: SSDT-RTXBOOT no pendrive, que corta no boot.

**Lido em 17/12 (v0.1.0-24):** `XeFBPlaneWM` = 80010041 00010041 00004007 x6: so o nivel 0 (65 blocos, 4 linhas) ligado. PSR desligado (bit 31 em 0), DC_STATE 0, DBUF 0x400-0x7ff (1024 blocos, 512 KB), linha 7,4 us. Sustenta a suspeita (a), nao prova: a prova e ligar os niveis 1 a 7 e ver o PC3+ sair de 0. Falta a latencia de cada nivel (pcode 0x6, `skl_read_wm_latency`) e a conta do `skl_compute_plane_wm`; risco: valor errado faz a tela piscar.

Boot WEX no mesmo dia: RC6 para ~78 s depois do boot, entao nao serve de comparacao hoje (fica para os testes do diario).

## 5. Fluidez e calor

Medido em 16/12 no boot nativo:

| Situação | Quadros/s | Pacote | Núcleos | UHD |
|---|---|---|---|---|
| Uso leve (app do Claude animando, abas do Safari abertas) | 30 | 26,8 W | 15,7 W | 0,6 W |
| Animação em tela cheia a 120 Hz | 118 | 42,4 W | 31,0 W | 0,5 W |

- **O painel chega a 120 quadros/s** em tela cheia (119 na 1ª medida). Numa janela pequena foram 89: ainda sem explicação.
- **A cópia do quadro não é o limite:** cerca de 1 ms, com o vblank acertado em 24642 de 24643 quadros.
- **O calor vem da CPU.** Parte é o `nvXeWaitVblank`, que girava um núcleo no último terço de cada quadro (até 2,7 ms). Trocado por sono com prazo (`IOLockSleepDeadline`), girando só os 0,25 ms finais. Compilado, ainda não testado; contadores `debug.nvaccel_iop_vbl_spin_us` e `vbl_late`.
- **Sistema diário** (16/12 13:04 e 13:06, abas do Safari ativas, `g15/medir/consumo.sh`): uso leve 26 a 37 W; animação a 120 Hz em tela cheia 19 e 23 W, WindowServer 35%. No uso leve a diferença para o XeGfx some no ruído das abas; a 120 Hz o XeGfx gastou cerca de 20 W a mais (42 W, WindowServer 65%), ainda com a espera antiga.
- **XeGfx com a espera nova** (13:17, uma medida): a 120 Hz em tela cheia 30,2 W e núcleos 19,1 W (antes 42,4 e 31,0), 118,5 quadros/s; em janela 31,4 W e 85 quadros/s; uso leve 23 a 25 W. O giro por quadro caiu para dezenas de µs. As abas do Safari não eram idênticas entre as medidas.
  - Efeito colateral: 904 de 13.699 quadros (6,6%) acordaram depois do vblank, pela folga de 1/8 dos temporizadores do macOS. Corrigido dormindo em duas etapas; compilado, não instalado.
  - Ainda cerca de 7 a 11 W acima do sistema diário a 120 Hz, com WindowServer em 68 a 80% contra 35%.
- Falta medir a RTX ligada sem driver (o pacote acima não a inclui).
- Depois disso: flip sem cópia (`xe-zerocopy-flip`).

### Minimizar e maximizar (16/12, `g15/medir/janelas.swift` e `compor.m`)

| Animação | Quadro médio | Preparo + GPU | Espera da tela | Cópia |
|---|---|---|---|---|
| minimizar | 25,6 ms | 20,8 | 3,9 | 1,0 |
| restaurar | 24,4 ms | 19,1 | 4,4 | 1,0 |
| maximizar | 23,6 ms | 18,6 | 4,0 | 1,0 |
| reduzir | 28,2 ms | 22,9 | 4,4 | 1,0 |

- Dá 35 a 42 quadros/s, com buracos de 40 a 100 ms. Para 120 seriam 8,3 ms por quadro.
- **Causa provável: CPU e GPU em fila.** O WindowServer prepara o quadro, e a troca (`NVDisplayPipe::performTransaction`, síncrona, `async_flips` 0) espera a GPU, o vblank e copia na mesma thread; só então começa o próximo.
- Na imitação (`compor`, CARenderer 1920×1080, cache quente): 22,4 ms por quadro, com 8,1 ms de CPU, 10,3 ms dentro da GPU e 16,7 ms do commit ao aviso de fim. Sobram cerca de 6 ms de atraso fora da GPU, ainda sem explicação. Nos apps quem espera é o `commit` do plugin (I-119, contra faixas; bit 64 do `xe-live` desliga).
- **Fase pesada do início:** 62% da CPU da imitação com cache frio é tradução de shaders com constantes, e só o `_szone_free` soma 28%. Com cache, o aquecimento cai de 26,5 para 6 s num app comum; no WindowServer ele se perdia a cada reinstalação (ver "Correções de 16/12").

## 6. Depois

- **RTX junto:** tirar `-nvoff` e ver se o driver da NVIDIA e o XeGfx convivem (dois aceleradores, dois plugins Metal). Sem isso não há HDMI.
- **Repouso (1º teste, 16/12 19:36, menu Repousar): o Mac não dorme.** A tela apagou, o sistema seguiu ligado e voltou normal
  ao mexer no mouse 2 min 44 s depois; `kern.sleeptime` = 0. Causa: `PMRD: System sleep prevented by kPMChildPreventSystemSleep`,
  e o único da lista é `.Display_boot`, o XeGfxIntelFB (CapabilityFlags 0x8010, com kIOPMPreventSystemSleep 0x10). A marca vem
  da classe da Apple de que ele herda (IONDRVFramebuffer). À parte, o WindowServer segura o pedido 30 s: "Display sleep not yet
  completed, defer ack of IOPM sleep".
  - Fechar a tampa também não dorme: `AppleClamshellCausesSleep` = No. Ligação com a marca acima: provável, não provada.
  - Não basta tirar a marca: sem guardar e refazer painel, PWM, plano e cursor, e sem suspender e retomar o i915 (o GuC pode
    perder o firmware no Deep Idle), o provável é acordar com a tela preta. Ordem: suspender/retomar o i915 sem dormir; salvar e
    repor a tela; só então tirar a marca, com boot-arg e desligada por padrão.
  - Registros: `xegfx-build/testes/repouso-20261216/`.
  - **Como o NullMoth 3.4.1 faz (lido em 16/12):** os kexts de tela dele herdam de `IOFramebuffer`, registram 2 estados de
    energia próprios (`registerPowerDriver`), sem a marca que proíbe o repouso, e respondem na hora (`kIOPMAckImplied`). O NVRM
    suspende e retoma a placa pelo gerenciador da NVIDIA, com um portão que segura os apps no meio. Na volta, a tela refaz o
    aviso `DidWake` do IOGraphics, senão o WindowServer espera para sempre (`docs/SLEEP-WAKE.md` de lá).
  - **Painel Intel:** `kexts/NVRM/accel/nm_hybrid_resume.h` + `NMIntelFB` guardam e refazem o painel eDP na ordem do i915
    (display 12 a 14, opção `nmhybridresume=1`). Serve de base para nós, com crédito, mas eles dizem que nunca rodou em hardware.
  - A espera de 30 s do WindowServer também acontece com o NullMoth neste G15 (`SONO-MACOS.md`): não é só nossa.
  - O nosso `XeGfx` já traz compiladas as funções do i915 (`i915_drm_suspend`, `i915_drm_resume`, `intel_uc_resume`); ninguém as chama.
- **Mouse BT conectado segura a porta (18/12, a investigar):** com a chave 1 e o segurador, o BT ligado sem aparelho mantem PC8
  (porta 81-92% suspensa, 3,0-3,5 W); com o G603 conectado e parado a porta fica 74-82% ligada e o pacote volta a PC2 (6-7 W).
  Proximo: contar no IntelBTPatcher (fork `scan-filter`, so leitura, numa sysctl) os eventos HCI e pacotes ACL por tipo com o mouse
  parado; decidir entre ocio menor (`ibtidle`, hoje 2000 ms) e atacar a origem (relato de bateria, atualizacao de conexao, sniff).
  O macOS nao poe o mouse na lista de aceitos (`accept list 0`), entao o filtro modo 1 nao resolve.
- **Repouso, plano de 18/12 (prioridade do usuario).** Conferido hoje: continua `System sleep preventers: .Display_boot`
  (XeGfxIntelFB, CapabilityFlags 0x8010); nenhum kext do XeGfx registra energia (o `XeGfx` tem `i915_pm_ops` e
  `intel_display_driver_suspend` compilados, ninguem chama); o XeGfxIntelFB nao sabe ligar o painel nem treinar o link (vive do
  modo do GOP). Sono do macOS aqui: Deep Idle, hibernatemode 0. Etapas:
  1. Diagnostico: boot-arg `-xefbsleep` (desligado por padrao) faz o XeGfxIntelFB registrar 2 estados sem a marca que proibe o
     repouso e responder na hora (como o NMIntelFB); no sono apaga o brilho e grava um retrato dos registradores da tela; na
     volta grava outro antes de mexer em nada e so religa o brilho. Responde: o que a tela perde e se a GPU sobrevive sem suspender.
     Risco: voltar com tela preta ou travada; reinicia pelo pendrive e le o `log show --last boot`.
  2. GPU: chamar `i915_pm_ops` (suspend/resume) pelo `XeGfx` nos estados de energia; testar antes sem dormir, por sysctl.
  3. Tela: refazer o painel na volta pela ordem do i915 (energia do painel, PLL, DDI, treino do link por AUX, transcoder, pipe,
     plano). Base possivel: `nm_hybrid_resume.h` do NullMoth (escrito para S3, nunca rodou em hardware, licenca PolyForm
     Noncommercial: avaliar antes de copiar) ou o codigo de tela do i915 ja compilado.
- **Vídeo por hardware:** não existe em nenhuma camada; a Mesa é compilada sem codecs. É o item mais caro e o que mais pesa no uso diário.
- **Panic do `spindump`:** uma CPU não responde ao NMI. O WTLIntelGfx tem um panic parecido em aberto (CPU com interrupções desligadas).

## Acompanhar no WTLIntelGfx

A base é a ponta do `main` deles em 30/11 (`137618a`). Fora dela há três ramos: `xe-next` (2 commits), `xe-zerocopy-flip` (1) e `intel-brightness` (1; aqui o brilho já foi resolvido de outro jeito).

## Resultados de 16/12

- **Modo manual:** estágios 1 a 6 passaram. Em 10 s de cálculo: 1844 lotes, 0 erros, 0 resets.
- **1º boot nativo: falhou.** O kernel fez a parte dele (7 estágios, tela armada), mas o WindowServer abortou em laço (12 relatórios; nos 3 abertos, `newLibraryWithURL: translation produced nothing for …/QuartzCore…/default.metallib`).
  - Causa: o pacote não levava `air-runtime/libLLVM.dylib`, que o plugin usa para ler os shaders. Reproduzido sem GPU: sem ele, 0 funções lidas; com ele, 180 lidas e 179 traduzidas.
  - A recusada é `variable_blur_copy_base_mip_compute` (imageblock). Efeito na tela ainda não conhecido.
- **2º boot nativo:** recusado pelas guardas da NVRAM, como previsto; por isso subiu sem Metal.
- **Correção:** `empacotar.sh` copia o `air-runtime` do driver NVIDIA instalado e reprova o pacote se o plugin não ler a biblioteca do QuartzCore (`leitor-teste.m`, com cache vazio). `instalar.sh plugin` troca só o plugin; `estagios.sh metal` testa Metal sem entregar a tela.
- **Metal na UHD, modo manual, plugin corrigido:** `mtlprobe` ok (cálculo 0 de 1024 errados, desenho ok). `mtlbench` ok a 2560×1600, 30 repetições, sem hang nem reset no log:

| Teste | mínimo | médio | máximo |
|---|---|---|---|
| limpar | 3,31 ms | 6,59 ms | 83 ms |
| copiar | 1,81 ms | 2,00 ms | 4,25 ms |
| desenhar | 3,70 ms | 9,03 ms | 155 ms |

- **3º boot nativo (plugin corrigido): `CONFIRMADO` às 12:28:54.** 1920×1080 a 120 Hz, Metal 3, sem hang, reset ou queda do WindowServer. Estágios 1 a 7 em 135 ms; tela armada aos 54,7 s.
  - WindowServer entre 120% e 170% de CPU nos primeiros 5 minutos, depois cerca de 27%. No relatório do macOS (primeiros 100 s), 37 de 44 amostras são tradução de shaders. No boot seguinte caiu pela metade.
  - Cerca de 32 quadros/s com a tela em uso. 
- **4º boot nativo: `CONFIRMADO` às 12:37:31**, sem hang. Fase pesada do WindowServer até 2 min 40 s de vida (cerca de 175 s de CPU, contra 410 s no anterior); depois, 3% a 7%. O cache ajuda, mas não cobre tudo; o que sobra ainda não foi medido (suspeita: compilação dos pipelines na ANV, que o plugin não guarda).
- **#239, `xe-visiondoc 8 10 intel`:** 615 s, 165 pedidos, 0 erros, nenhum hang ou reset no log do i915, GPU a 1450 MHz. Uma rodada só; falta a versão com duas cópias.
- **Resultado errado sem aviso (aberto):** lendo as mesmas 4 imagens, a CPU acertou 12 de 12 leituras. A UHD teve 2 leituras vazias e 2 bem piores em 14. O `xe-visiondoc` não percebe isso, porque só conta pedidos sem erro. Prova: `confere.swift` em `xegfx-build/testes/`.
- **5º boot nativo: `CONFIRMADO` às 13:14:37.** Três confirmados, sem hang; a meta da etapa 2 está cumprida. A fase pesada do WindowServer voltou a durar cerca de 6 min (com o Safari abrindo junto): o cache não está resolvendo. Os relatórios `shutdown_stall` já existiam em 15/12, antes da instalação.

### Correções de 16/12, 13:45 (instaladas às 14:04; troca assíncrona medida às 14:20)

- **Troca assíncrona no painel Intel** (`nvXeSwap*` em `nvrm-accel.cpp`): esperar a GPU, esperar o vblank e copiar saem de `performTransaction` para um trabalhador, que avisa o pipe no fim. A `IOAcceleratorFamily2` marca a troca como pendente antes de chamar o driver e só executa a próxima quando esta termina (`event_interrupt_gated`, desmontada), então a superfície não volta cedo.
  - Volta ao modo antigo na hora: `sudo sysctl debug.nvaccel_iop_xe_async=0`.
  - Conferir: `debug.nvaccel_iop_xe_async_ok` sobe; `_stuck` e `_lost` ficam em 0.
- **Cache de shaders:** correção do diagnóstico anterior. O nome das entradas levava o SHA da `libnvmtl_translate` já assinada; cada instalação assina de novo e invalidava o cache inteiro. Agora usa o `LC_UUID`, igual antes e depois da assinatura. O primeiro boot depois da troca ainda é frio. Falta confirmar no WindowServer.
- **Tradutor:** no `g15/medir/traduz.c`, `_szone_free` aparece em 49% da CPU (o macOS zera cada bloco liberado). Um alocador próprio no tradutor deve cortar boa parte disso; não aplicado.

Mesmo boot, sistema calmo, uma rodada de 6 repetições por modo (`janelas 6`), tempo médio por quadro:

| Animação | Síncrona (`xe_async=0`) | Assíncrona (`=1`) |
|---|---|---|
| minimizar | 18,8 ms (53/s) | 15,2 ms (66/s) |
| restaurar | 18,2 ms (55/s) | 14,9 ms (67/s) |
| maximizar | 28,4 ms (35/s) | 24,2 ms (41/s) |
| reduzir | 20,7 ms (48/s) | 22,1 ms (45/s) |

- 2.686 quadros pelo trabalhador, 0 presos, 0 perdidos, 0 resets. `vbl_late` 0 (antes cerca de 6,6%): o sono em duas etapas funcionou.
- A mediana fica em 17 ms, dois vblanks: o quadro não fecha em 8,3 ms. Suspeita: tempo de GPU (cerca de 10 ms na imitação). A conferir.
- No início pesado a espera pela GPU estourou 100 ms 62 vezes (também acontecia antes); nesses casos o quadro vai para a tela possivelmente incompleto.
- Boot frio, com a etiqueta nova do cache: WindowServer calmo só aos 7 min 23 s. Falta o segundo boot para provar o cache.

### Tela: brilho, Hz e resoluções (XeGfxIntelFB 0.13, confirmado pelo usuário no 3º boot)

No 2º boot a barra de brilho não mexia, só havia 1920x1080 e 960x540 e não dava para escolher Hz. A tela era
reconhecida (EDID completo, 120 Hz); faltava o kext oferecer o resto.

- **Brilho, causa (desmontagem do AppleBacklight 180.12 e registro do sistema):** o `AppleIntelPanelA` procura a curva do
  painel pela chave `F<_UID do PNLF>T<produto do EDID>` (aqui `F19T0738`). Sem ela, cai na `Default`, de 8 bytes, e nesse
  caminho põe um objeto nulo no dicionário `ApplePanel`: `setDisplay` devolve falso e o `brightness` nunca aparece. No dia a
  dia quem põe a curva é o WhateverXe/WhateverGreen, que não carregam no pendrive. Agora o próprio kext a acrescenta, para
  qualquer painel, na consulta `bklt`, que vem logo antes da procura. Curva do WhateverGreen, creditada no NOTICE.
- **Hz:** nativo, 90, 60 e 48, só os que cabem na faixa do EDID (1.4, frequência contínua). A troca muda apenas o total de
  linhas, com o mesmo relógio de pixel (o caminho LRR do i915). Desligado se o firmware deixou VRR ou PSR ativos.
- **Resoluções:** 1600x900, 1440x810, 1280x720 e 1024x576 (em outros painéis, as da mesma proporção). O quadro continua na
  mesma memória e com a mesma largura de linha; o escalador do pipe A amplia. O XeGfxAccel passou a perguntar o tamanho
  atual a cada quadro. HiDPI continua só no tamanho nativo (960x540): um intermediário, como 1280x720 HiDPI, pede um
  quadro maior que o painel e memória nova.
- **Resultado (3º boot, 19:07):** brilho, troca de Hz e de resolução funcionam; o usuário achou o sistema bem mais
  responsivo desde o início. Registro: `F19T0738: generic curve added`, 5 tamanhos e 4 taxas, o painel aceita ignorar o MSA
  (DPCD 007 = c0). 0 quadros recusados, 0 hang. Defeito: no mínimo da barra a tela apagava.
- **Mínimo do brilho (0.15, confirmado pelo usuário no boot de 16/12):** o primeiro nível da curva era 0, o mesmo valor que desliga a tela. Agora é 1,
  e os níveis começam no mínimo que o firmware da máquina declara na VBT, lida do OpRegion (aqui 13/255, o mesmo do i915);
  sem VBT legível, 13/255. No boot, a leitura da VBT falhou (`firmware table -1`) e valeu o 13/255 de reserva, igual ao
  da tabela. Suspeita: o teste de alinhamento do ASLS em `vbtMinBrightness`, que o i915 não faz. Corrigir na próxima versão. Ajuste manual: boot-arg `xeintelfbblmin=<0-64>`. Teste fora do kernel: `harness/vbt_min.cpp`.
- **Outras placas (0.14):** o brilho só ligava em display 12 (Tiger/Rocket Lake, Alder/Raptor Lake-S).
  Agora vale para todas as gerações do kext: usa o controlador PWM que o firmware deixou ligado (são dois do Ice Point em
  diante). Painel com brilho só por AUX ainda não é atendido. O `tools/report.sh` passou a trazer o que o kext decidiu.
- **Para ler o resultado:** `ioreg -lw0 -r -c XeGfxIntelFramebuffer -d1 | grep XeFB`.
- **Saída de emergência:** ligar sem o pendrive, ou boot-args `-xeintelfbnomodes` (modos) e `-xeintelfbnobl` (brilho).

## O que aproveitar de fora (levantamento de 16/12)

Lidos: as 25 issues e os 2 PRs abertos do `watchthelight-labs/WTLIntelGfx`, e o `nullmoth/nvidia-macos-driver` 3.4.1. Nosso plugin e o tradutor vêm dele, da 2.6.2 (NOTICE; 96% e 99% das linhas em comum, medido em 16/12). Nosso ramo já contém todo o `main` da base. Os itens 1, 2, 3 e 7 foram aplicados em 16/12 (seção seguinte); os outros, não.

| # | O quê | Origem | Estado no nosso código |
|---|---|---|---|
| 1 | Dobrar as constantes do shader único do QuartzCore: tradução 1,6 → 0,48 s, SPIR-V 700 → 20-35 KB (números deles; só nas variantes não genéricas) | NullMoth `ce9fe2a`, LGPL | falta; `git apply --check` passa limpo |
| 2 | `nvmtl.execution` com prioridade interativa no WindowServer | NullMoth PR 739; WTL #30 | falta: a fila `ahead` é interativa, a `execution` não |
| 3 | Copiar só os descritores que mudaram: +15% de fps no ThinkBook 285H | WTL #30 | falta; `nvmtl_snapshot_set_*` é cerca de metade do tempo da thread principal fora da espera no `compor` |
| 4 | Texturas com mipmaps sobre buffer (108x108, 7 níveis) recusadas; lá causavam quadros de 73-188 ms e 8,8% de estouros | WTL #31 | recusa existe; ligação com os nossos 62 estouros é suspeita |
| 5 | `vmap()` deixa páginas sem entrar na tabela; pânico se o 1º toque for com spinlock | WTL #26 | falha existe em `xg_vm_map_ranges`; não vista aqui |
| 6 | Aquecer variantes gravadas em segundo plano | NullMoth `e35f132` | falta; não aplica limpo |
| 7 | Marcar cada superfície uma vez por commit | NullMoth `b7e8013` | falta; aplica limpo |

- Já temos: buffers só de leitura sem cópia (I-122/I-123) e trava própria do `nvmtl_surface_writers`, dois dos quatro defeitos da WTL #30.
- PR 28 (futex abaixo do macOS 14.4): não serve ao Tahoe. PR 25 (cursor por hardware): só interessa se o nosso cursor estiver por software; conferir.
- Os patches do `Fromnowon/ThinkBook-14-G7-IAH-Hackintosh` (37, vários de animação) não têm licença declarada pela API do GitHub: usar a ideia e reescrever, com crédito, ou pedir permissão.
- Aviso da WTL #31: aumentar a espera de 100 para 250 ms piorou (fantasmas). Não fazer.

## Decisão de 16/12: driver para outras máquinas Intel, não só o G15

Mais gente testando dá mais dados, mais depuração e mais sugestões. O código comum não leva nada fixo do G15; o que for da máquina vai para um perfil.

Feito em 16/12:

1. Ids: `XEGFX_IDS="a7a0 46a6" bash g15/empacotar.sh` grava os ids reais nos quatro kexts. Sem isso continua o `ffff`, o modo seguro.
2. O código comum já usava só `xegfxboot=1`; os scripts aceitam `-xegfxteste` além de `-g15xegfx`.
3. `g15/instalar.sh` sem o assinador só segue com `ADHOC=1`. Ainda não foi usado em outra máquina: exige uma coleção auxiliar já existente e kexts do dia a dia para comparar.
4. README, CONTRIBUTING, modelos de relato e `tools/report.sh` (sem dados pessoais).
5. Firmware `adlp_guc_70.bin` entra se estiver na pasta; nesta máquina só há o de Tiger Lake, então o pacote daqui não serve a Alder/Raptor Lake-P nem a Meteor/Arrow Lake.

Regra: só listar como compatível a GPU que alguém testou e relatou. Hoje, deste repositório, só `8086:a78b`.

### Melhorias aplicadas em 16/12 (pacote 20261216-171130)

- **Tradutor** (NullMoth `ce9fe2a`): nos 3 `fixed_frag` deste macOS com 6 conjuntos de constantes cada, 97,4 s -> 38,5 s de CPU. Variantes específicas cerca de 3,7x mais rápidas e ~700 KB -> 20-28 KB; a genérica sai idêntica. `g15/medir/traduz_constantes.py`. Sem `spirv-val` aqui: a validade dos shaders novos se apoia na verificação do NullMoth.
- **Descritores:** o código já copiava só o que faltava, mas criava um conjunto novo a cada mudança. Agora até 8 recentes são reusados quando o conteúdo confere. Na simulação aleatória, 30% menos conjuntos novos e 27% menos escritas; o ganho em quadros só o teste na máquina diz. `NVMTL_DESC_CACHE=0` só desliga num plugin compilado sem `RELEASE=1`: a versão instalada apaga as variáveis `NVMTL_*` ao abrir.
- **Defeito antigo corrigido:** o atalho que troca só a tabela de endereços dava como atuais buffers que tinham mudado. `g15/medir/teste_descritores.py` mostra 564 ligações erradas em 360 mil desenhos no código antigo e 0 no novo. Se isso acontecia na prática, e se tem relação com o OCR errado, não se sabe: refazer o teste de OCR.
- **Fila `nvmtl.execution`** interativa só no WindowServer; uma marca por superfície por commit (NullMoth `b7e8013`).

### Resultado do 1º boot (16/12, 17:13, cache frio)

- Estágio 7, sem falha, hang, reset, quadro preso ou perdido. WindowServer calmo aos ~5 min 25 s (antes 7 min 23 s).
- `compor 8`: 46 -> 55,6 quadros/s; CPU por quadro 8,1 -> 6,9 ms; aquecimento 26,5 -> 11,7 s. Dentro da GPU continuam ~10 ms por quadro: é o limite agora.
- `janelas 6`, duas rodadas (ms por quadro): minimizar 15,8 / 16,5 (antes 15,2); restaurar 16,0 / 16,3 (14,9); maximizar 20,7 / 23,4 (24,2); reduzir 20,3 / 20,1 (22,1). Nas animações reais, praticamente igual.

### QuickTime maximizado derrubava o WindowServer

- 17:27:33, SIGILL em `CFRelease(NULL)`, dentro de `AVFPixelProcessCore_PrepareToTransferImages` (AppleGVACore). Mesma pilha da WTL #19, que segue sem causa lá.
- Causa: o QuartzCore entrega a camada de vídeo que cobre a tela ao SkyLight ("detached"), e este converte YCbCr pelo AppleGVACore. A biblioteca procura no acelerador `IODVDBundleName` (nome do driver VA da Intel) e `IOVARendererID`; o nosso não tem nenhum dos dois.
- Publicar as propriedades não resolve: sem um driver VA carregável, ou com id desconhecido, a própria biblioteca aborta (`createGPUAccelerator, plugin == NULL`). Lido na desmontagem, não executado.
- Correção: no WindowServer com GPU Intel, o plugin liga a opção `CA_DISABLE_DETACHED` do QuartzCore, achada pelo nome. A camada fica no desenho Metal normal, como em janela.
- Testado em processo próprio: liga quando o processo se chama WindowServer, não liga em outro. Depois confirmado na máquina (abaixo).
- **2º boot (16/12, 18:38, pacote 20261216-173409):** o usuário repetiu o teste do QuickTime e funcionou. O WindowServer seguiu o mesmo processo desde a entrada, sem relatório de queda, sem hang e sem quadro perdido. Testado com um vídeo só; formatos e HDR não foram variados.
- Nesse boot o WindowServer estava em ~30-35% de CPU a menos de 3 min do boot (no anterior só baixou de 30% aos ~5 min 25 s). Combina com o cache de shaders valendo entre boots; o cache em si não foi medido.

### OCR (Vision) errado na UHD: o que já se sabe (16/12)

- O defeito é do caminho pela GPU. Com a GPU negada só ao processo (`sandbox-exec`, liberando apenas o `IOSurfaceRootUserClient`): 36 de 36 páginas certas, iguais entre si, ~3,4 s cada. Com a GPU: 14 de 72 ruins (menos de 90% das palavras), ~9 s cada.
- O modo "cpu" do `confere` **não** tira a GPU: os modelos rodam nela do mesmo jeito (Espresso/MPS, chamados pelo TextRecognition). Conclusões antigas baseadas nesse modo não valem.
- A redução da página (VideoToolbox e CoreImage) sai certa: 0 diferenças em 300 repetições em sequência e em 960 com seis ao mesmo tempo. Mas pelo VideoToolbox custa 538 ms com a GPU e 28 ms sem ela; causa desconhecida.
- Teste curto (8 linhas por página, 48 leituras por configuração, plugin sem `RELEASE` carregado só no processo). Ruins: normal 5, 9 e 7; `DEBUG_WAIT_EACH=1` 8; `NO_HEAP_ALIAS` 7; `COMMIT_AHEAD=0` 9; `NO_POOL_REUSE`+`NO_BUFREUSE` 10; `NO_RES2` 4; `DESC_CACHE=0` 8. Nenhuma elimina o erro; o 4 está dentro da variação.
- Ressalva: o plugin instalado também é carregado no processo. O de depuração recebe commits (151 em 4 páginas); os do instalado não foram medidos.
- **Resolvido no teste curto com a base 3.4.1 (16/12, 22:45 a 23:21, mesmo boot pelo pendrive, kexts da 0.1.0).** 48 leituras cada, ruins/vazias: plugin e tradutor da 0.1.0 6/5; plugin 3.4.1 + tradutor da 0.1.0 0/0; plugin da 0.1.0 + tradutor 3.4.1 15/7; os dois 3.4.1 12/0 (sempre a mesma página, 45/69). O erro aleatório era do plugin. Qual mudança da 3.4.1 o tirou não foi isolado.
- A página fixa em 45/69 era do tradutor 3.4.1, que passou a usar o filtro linear do hardware em amostras por pixel. Trocar só os 6 shaders afetados no cache leva a 51/69 (igual a sem GPU); trocar os outros 65 não muda. Padrão agora é a conta exata (`c5b8582`): 48 leituras, 0 ruins.
- Páginas cheias (`confere`, pacote 20261216-231515): 36 de 36 boas e iguais entre si por página (453/458, 472/487, 455/457, 496/503). Na 0.1.0 eram 14 ruins em 72. Sem GPU a segunda página dá 484: resta uma diferença fixa de 12 palavras, causa desconhecida.
- Tempo: 9 a 16 s por página, com o Safari tocando vídeo; as ~9 s da 0.1.0 foram em outro boot e carga. Não comparável, mas sem GPU são ~3,4 s: a lentidão segue aberta.
- Medidas em `xegfx-build/testes/ocr-341/` (`cruz.txt`, `paginas.txt`).

### Base 3.4.1 em uso e os apagões do boot (16/12, boot das 23:32)

Usuário confirmou: vídeo no QuickTime em tela cheia sem queda; nada preto nem piscando em uso. 0 quadros perdidos, sem hang.

Apagões relatados no boot (diz que sempre ocorreram). Medido nos logs de 8 boots do dia (6 com XeGfx, 2 ou mais diários):
- **~55 s antes do WindowServer:** igual no boot diário (19:47). Não é do XeGfx.
- **Barra até a tela de login:** cache de shaders frio 13,5 a 15,8 s (17:14, 22:01, 23:33, após trocar plugin); quente 2,0 a 2,4 s (18:39, 19:08, 19:24); diário 1,4 a 1,7 s.
- **Apagão logo antes do login:** troca de 120 para 90 Hz. O firmware liga em 120 e o macOS aplica os 90 Hz salvos (`Setting mode 0x2001`). Só nos boots com 90 Hz salvo (19:24: 0,7 s; 23:33, cache frio: 3,5 s). Ideia: o kext já começar no último Hz usado.
- **Primeiro apagão, quando a UHD assume:** a primeira reconfiguração leva 0,6 a 0,9 s, contra 0,04 s no diário. Causa não isolada; a queda de luz sugere o brilho salvo sendo aplicado, sem prova.
- **Duas piscadas após a senha:** não há troca de modo nesse momento. Causa não achada.
- **Boot seguinte (23:44, cache quente, 120 Hz salvo):** usuário achou "sem comparação" mais rápido. Barra até o login 2,3 s; uma só reconfiguração (1,0 s), sem o apagão antes do login. Continua uma piscada depois da senha, sem troca de modo. A transição do loginwindow chama `CGSInitializeGamma` nesse trecho: suspeita, não prova. Falta saber se o boot diário também pisca.
- **Correção: a barrinha que volta não é só a troca de barras.** No boot só com a RTX e no XeGfx a barra do login começa no mesmo ponto (44,3% e 43,8%), e o usuário não lembra da volta na RTX.
- **Defeito achado: a captura de tela feita pelo WindowServer é lida antes de a GPU terminar.** Janela parada, capturada pelo próprio dono (`xegfx-build/testes/foto/foto2.m`): pela cópia, 0 de 8 (220x60) e 0 de 8 (1500x900, 25 a 64% de pixels zerados) completas, e continuam assim; pela superfície, 2 de 16 completas na hora e 16 de 16 após 20 ms. O loginwindow usa uma foto da tela nas transições, então isso pode causar a barra que volta e a piscada depois da senha (hipótese).
- Causa provável no código: na NVIDIA, `IOSurfaceLock` provoca o page-off, que espera a marca pendente (`nvSurfWaitReady`). Com a imagem nas páginas da própria superfície (Intel) não há page-off, e o WindowServer não espera mais cada composição desde que as marcas foram ligadas. 
- **Provado fora do WindowServer (17/12):** um teste com o nome de processo `WindowServer` (`testes/foto/sup2.m`) lê 0 de 60 superfícies completas sem espera e 60 de 60 com ela. A primeira prova ao vivo (chave `xe-live` 40) foi inválida: o bit 32 exclui o WindowServer; o certo é 8.
- **Correção no plugin (`nvmtl_ws_read_back`, só Intel e só WindowServer):** quem desenha numa superfície espera o fim (até 100 ms), menos nas do painel, reconhecidas por serem grandes (>= 1024x600) e desenhadas mais de 4 vezes. Teste: 1440 de 1440 completas; a superfície repetida só espera nos 4 primeiros envios. A/B: bit 65536 em `xe-live`.
- Limite: um gravador de tela que reaproveita superfícies grandes não é coberto. A regra exata exige o kext dizer qual superfície está no painel (fase híbrida).
- **No WindowServer de verdade (boot de 17/12, 00:03):** 32 de 32 capturas completas na hora (antes, 5 a 7 de 32). O usuario viu: sem piscada depois da senha, uso fluido; a barra ainda voltou de 100% para 98% e 70%.

### Quadros antigos no painel (17/12)
- Relatos: a barra do login volta; no Novabench a lua volta um pouco e segue.
- **Medido:** `testes/foto/ordem.m` (quadros numerados, carga ajustavel). Ate 20 ms de GPU por quadro, 0 esperas esgotadas; com 119 ms, 52 esgotadas em 55 trocas. As capturas da janela nunca voltam: o app entrega na ordem, o defeito fica na copia para o painel.
- **Causa no codigo:** `nvXeSwapCopy` desistia em 100 ms e copiava a superficie assim mesmo, ainda com um quadro antigo. O boot teve 11 dessas esperas. Que sejam elas a barra e a lua e a explicacao provavel, ainda nao provada no painel.
- **Correcao (kext XeGfxAccel):** espera ate 1 s; se nao ficar pronta, mantem o quadro do painel. `debug.nvaccel_iop_xe_async_slow` conta os atrasos acima de 100 ms e o log diz a superficie e o tempo. Compilada, nao instalada.
- **Provado no painel (`testes/foto/painel.sh`, le a tela pela sonda `cap`):** GPU a ~132 ms por quadro. Como era: 5 voltas em 24 quadros (`41 40 44 43 48 47`), 45 esperas esgotadas. WindowServer esperando tudo (`xe-live` 8): 0 voltas e 0 cortes em 41 quadros (e 0 em 64 a ~81 ms). Sem esgotar o limite (81 ms), 0 voltas como era.
- `debug.nvaccel_surface_gpu_on=0` NAO serve de prova: da voltas e cortes ate a 81 ms, sinal de que parte das composicoes sai sem espera nenhuma. Caminho exato nao identificado.
- Novabench: gravador validado (`g4.m`) viu 1 volta em 105 quadros, na tela de carga; o app entrega certo. O usuario viu tambem o texto digitado em outro app voltar: e o quadro final.
- Depois de instalar: repetir `painel.sh`; o esperado em "como e hoje" a 2600 e 0 voltas.
- **Kext com a espera de 1 s, instalado e bootado (17/12, 00:35):** o usuario viu a barra do login parar de voltar, os apps minimizados na Dock deixarem de sair cortados ou sumir, e o Novabench concluir pela primeira vez (causa nao isolada). 35 composicoes levaram 117 a 158 ms e foram esperadas; 1 nao ficou pronta em 1 s, no login. O Novabench ainda volta quadros.
- **Segunda causa: quadro adiantado, nao velho.** Em `painel.txt`, em 9 de 11 voltas o numero menor ainda nao tinha aparecido. Lido na IOAcceleratorFamily2: a fila do pipe aceita 4 transacoes (`wait_for_queue_slot_gated`) e o WindowServer usa 3 superficies (ids 2, 5 e 14). Com a GPU ocupada ele redesenha uma superficie que ainda esta na fila.
- So esperar a GPU do quadro anterior no plugin nao bastou: 45 de 300 trocados na imitacao com outro app ocupando a GPU (106 a 165 sem ela).
- **Correcao (kext + plugin):** o kext anota cada quadro em `submitTransaction` e o tira quando a copia chega ao painel; o plugin pergunta pelo seletor 4 antes de enviar trabalho numa superficie do painel. Contadores `debug.nvaccel_iop_xe_queue_{waits,timeouts,us_max}`; A/B: bit 131072 em `xe-live`.
- **Bootado (17/12, v0.1.0-13):** `painel.sh` em "como e hoje": 0 voltas e 0 cortes a 1600 (35 quadros) e a 2600 (20 quadros; antes, 5 em 24). **Mas `queue_waits` ficou em 0: a espera da fila nao agiu no teste**, e o merito pode ser da espera de 1 s, que nao tinha sido medida sozinha no painel. O kext responde certo a um cliente de teste (`testes/foto/fila4.c`: 16 a 98 ms, 0 esgotadas).
- A 2600 o painel mostra quadros de dois em dois; com o WindowServer esperando tudo, todos. Ou a sonda perde copias em rajada, ou a tela perde fluidez com a GPU cheia. Aberto.
- **PONTO DE PARADA (17/12): o Novabench ainda volta a lua com a v0.1.0-13.** Contadores depois da rodada: `queue_waits` 16 (16 sao do `fila4`, o teste direto), `async_slow` 146. O usuario confirma corrigidos: barra do login, apps minimizados na Dock e fluidez logo ao iniciar.
- Retomar por aqui: (1) ler o painel DURANTE o Novabench, nao so com `ordem3`, que ja da 0 voltas; (2) contar no kext cada chamada do seletor 4 e o id da superficie de cada copia, para saber se o WindowServer passa pela consulta e se a ordem das copias esta certa; (3) experimentar o Novabench com `xe-live` 8 (WindowServer espera tudo), que no painel deu 0 voltas em todas as medidas e nunca foi tentado com ele. Se a lua parar, a causa esta numa composicao enviada sem espera; se nao, esta antes do WindowServer.
- **17/12 14h30, v0.1.0-24: a lua ainda mostra quadro atrasado** (usuario), mas `async_slow` subiu so de 180 para 182 na rodada (146 depois da v0.1.0-13) e `queue_waits` ficou em 0: com as prioridades o WindowServer quase nao atrasa mais, e a espera do painel perde forca como causa. No codigo: o plugin entrega (`presentDrawable`) so depois da GPU, e as marcas de superficie sao contadas por dono.
- O nb3d e Unity 6000.0.43f1 com ceu Enviro (a lua e uma luz da cena). Seis programas de GPU dele eram recusados pelo tradutor (`atomic i32 pointer targets Array`): corrigido, nao bootado. Se isso muda a lua, nao se sabe. Aberto sozinho o nb3d fecha em 2 s: so roda pelo Novabench.
- Teste que separa: `testes/foto/lua.sh` (`xe-live` 8 durante o Novabench).
- **Rumo decidido pelo usuario (17/12): levar tambem o `XeGfxAccel` para a base NullMoth 3.4.1.** Hoje so o plugin e o tradutor estao nela; o kext parte da 2.6.2. Comparado: `nvSurfWaitReady` (limite de 100 ms), `nvSurfMark` e `isTransactionComplete` sao iguais nas duas; `performTransaction` e `nvAccelIopFlip` mudaram e ainda nao foram analisados; cerca de 700 linhas da 3.4.1 faltam no nosso. As correcoes de 17/12 (espera de 1 s e fila do painel) precisam ir junto, porque a 3.4.1 nao as tem. O kext atual fica como volta.
- O usuario roda o Novabench so com a RTX (NullMoth) sem defeito. Nao isola a causa: a RTX e muito mais rapida e mal chegaria aos 100 ms, e o caminho ate o painel e outro.
- **Novabench 3D, informado pelo usuario (17/12):** XeGfx 3 fps, WEX (driver da Apple) 4 fps, nota 22 nos dois; RTX 100 fps (limite do teste); Linux cerca de 5 fps, de memoria. Os fps sao inteiros, entao 3 contra 4 pode ser quase nada ou ate 25% ou mais: medir o tempo por quadro antes de concluir. A cerca de 300 ms por quadro, toda composicao disputa a GPU com o app.
- **Referencia na mesma placa (usuario, 17/12): no WEX a lua nunca volta, so anda aos trancos.** Com carga parecida (4 fps), a ordem se mantem: a volta e defeito do nosso caminho, nao limite da UHD. Criterio de pronto: trancos sim, volta nunca. Repetir o `ordem3` com ~300 ms de GPU por quadro (o teste de 17/12 parou em 132 ms).
- O gravador `g4.m` so olha a janela e viu 1 volta em 105 quadros, na tela de carga.
- Uma composicao por boot nao fica pronta em 1 s (no login em um; no primeiro teste do `painel.sh` no outro). Aberto.
- Aberto: com a GPU ocupada, a composicao fica na fila atras do app. Prioridade maior para o WindowServer e o passo seguinte.
- **As 4 faixas de prioridade, iguais as da Apple (17/12, compilado, nao bootado):**
  - Como a Apple faz (medido no WEX e lido na familia): fila do Metal em 1 de frente e 2 de fundo; `setGPUPriority:` aceita 0, 1, 2, 4 e 5; `IGAccelCommandQueue::setPriority` traduz 0..5 em faixa 0, 2, 3, 3, 1, 0. A de fundo so vale quando `clientHasPrivilege("foreground")` nega (`PRIO_DARWIN_BG` nao nega). Qualquer processo consegue o 0; o WindowServer tem 4 filas nele; Safari e WebKit usam a faixa 1.
  - Aqui: o plugin guarda o pedido e, no envio, muda a prioridade do contexto do i915 (`xegfx_anv_set_priority` no Mesa) so quando a faixa muda: 1023, 512, 0, -512. Uma fila Vulkan por processo continua: o i915 usa a prioridade do momento do envio e o GuC sobe o contexto ate a maior em andamento, entao o WindowServer nao fica com uma fila dele presa embaixo de um app (o que travou o XeGuC v24). Kext: 1023 -> faixa 0, e `CAP_SYS_NICE` liberado.
  - Testado na GPU simulada do Mesa: sequencia certa em todos os niveis; com kext antigo recusa uma vez e fica no normal; com Mesa antigo nao faz nada.
  - No boot: `sudo bash testes/foto/prio.sh` (composicoes por segundo com a GPU cheia, com e sem; chave 262144). O Mesa novo muda a identidade do cache de pipelines: o primeiro boot refaz os shaders.
  - Aberto: prioridade de fundo guardada, nao aplicada.
  - **Bootado (17/12, v0.1.0-22): sem ganho no `prio.sh` e com um defeito.** Composicoes/s com GPU cheia: com 23 e 40, sem 47 e 23 (ruido). A carga era um desenho so. Com `lat.m` (trabalho curto): pedido 2 ficou parado 10 e 18 s (faixas do GuC sao estritas; `dpc_promote_time` nao ajudou), e 0 esperava o quadro inteiro do app como o 1.
  - Causa da espera: o ANV desliga a preempcao por 3DPRIMITIVE em gfx 12.0 (constantes do VS corrompidas na troca por objeto) e so deixa a troca em `MI_ARB_CHECK`, que ninguem emitia. Agora ha um no fim de cada passagem. `carga 60 10000 s 60` (60 passagens, 175 ms): espera 159 -> 4 a 5 ms; app 175 -> 230 ms, com WindowServer e WebKit levando a parte deles. Parada antes do ponto nao muda nada. Imagem conferida sob disputa (`certo.m`, `certo2.m`): 457 quadros, 0 errados.
  - Promocao por tempo no kext (`xg_aging_worker`, 100 ms): 3 -> 2 em 200 ms, 2 -> 1 em 2 s. Compilada, nao bootada.
  - **Bootado (17/12 14h20, v0.1.0-24), `prio.sh` em duas voltas iguais** (composicoes/s com GPU cheia, 60 passagens | quadro do app): tudo ligado 117,6 e 116,8 | 209 ms; sem prioridades 75 e 75 | 190 ms; sem pontos de troca 12 e 12 | 167 ms; sem os dois 6,2 e 6,2 | 166 ms; sem carga 117. Ultima faixa com GPU cheia: metade ate 155 ms, pior 263 ms (antes 10 a 18 s parada). lost 0, timeouts 0. Falta o Novabench.
  - Efeito esperado no Novabench: tela mais fluida e talvez menos fps. Comparar com `xe-live` 524288.
  - Aberto: quadro de uma passagem so nao e interrompido; gfx 12.5+ nao mudou (nao testado).

### A tela inteira volta, nao so a lua (17/12, 16h)
- `lua.sh` (`xe-live` 8): a lua ainda volta, com 5599 composicoes e 0 atrasadas. O usuario ve o mesmo nas letras que digita durante o Novabench: e a tela toda.
- **A sonda `cap` nao serve para isso:** ler 384x384 do painel (memoria sem cache) segura cada copia por dezenas de ms e so deixa umas 12 leituras por segundo. O primeiro `testes/volta` deu 0 voltas nos quatro modos por causa disso; nao prova nada. O `painel.sh` tem o mesmo limite.
- Nova sonda no kext: `debug.nvaccel_iop_clk` le 60 pontos de um relogio desenhado na tela, em todo quadro, sem tirar a copia da fila. `testes/volta/volta.sh` reveza quatro modos durante o Novabench e diz se o quadro ja chegou velho na superficie, se a superficie mudou durante a copia ou se outro escreveu no painel. Compilada, nao bootada.
- Cursor: por hardware (CUR_CTL 0x23, base fffa0000), FBC desligado. A imagem era regravada no lugar durante a varredura; agora alterna quatro posicoes de 128x128. Compilado, nao bootado.
- **v0.1.0-27 bootada (17/12 16h31).** Usuario: a parte do Novabench que ficava preta apareceu, imagem completa pela primeira vez (tradutor, `c27b816`). Os quadros ainda voltam. Circulo do mouse: sem resposta ainda.
- `volta.sh` rapido (relogio que muda em todo quadro): 5673 quadros com o Novabench, 0 voltas, 0 mudancas durante a copia, 0 escritas de outro no painel. A copia do kext esta certa para o que muda sempre.
- Suspeito: area que muda pouco nao e atualizada numa das 3 superficies do WindowServer (ids 2, 13, 14; com carga o rodizio e irregular, uma chega a ficar centenas de quadros sem uso). `volta.sh` agora usa o relogio lento (cada linha 4 vezes por segundo). Nao rodado.
- `volta.sh` com relogio lento (17/12 16h37): 3963 quadros com o Novabench, 0 voltas. Cai o suspeito da area que nao e atualizada nas 3 superficies, ao menos para camadas simples. No codigo e em `ordem3` (3 jeitos de entregar, ate 291 ms de GPU por quadro): app espera a GPU no commit, 0 voltas.
- Proximo, sem instalar: `testes/volta/lua3.sh` guarda durante o Novabench o recorte do painel (`painel.raw`) e a janela do 3D (`janela.raw`) e conta em qual dos dois o quadro volta. Se em nenhum: filmar a tela em camera lenta (defeito depois da memoria do painel).
- **`lua3.sh` (17/12 16h46): o quadro volta NO PAINEL 4 vezes em 57 s (recorte identico ao anterior, por ~0,25 s).** A janela: 1, na carga. A contagem da janela nao inocenta o app: a foto e lida 1,2 s depois.
- **Defeito achado e corrigido no plugin: "agendado" cedo demais.** Nossa superficie e desenhada nas proprias paginas e nada no kernel faz o WindowServer esperar a escrita de um app. O aviso de agendado saia 0,3 ms depois do commit, com 770 ms de GPU pela frente (`testes/foto/agendado.m`: no aviso, a superficie mostrava o quadro anterior). O UnityPlayer chama `present` de dentro desse aviso (desmontado: 0x11ed275 e 0x11ed2f8) e o Electron tem o mesmo mecanismo. O commit do app esperava a GPU, mas o aviso corre em outra fila. Agora, no Intel e fora do WindowServer, o aviso sai depois da GPU. Chave 1048576 no `xe-live`.
- Falta confirmar no Novabench. Pode nao ser a unica causa: o `lua3` ainda perdeu 14 composicoes por espera de 1 s esgotada, talvez por causa da propria sonda (caminho sem a fila).
- **RESOLVIDO (17/12, v0.1.0-30): o usuario rodou o Novabench e nao viu mais nenhuma volta.** Confirmacao a olho; o `lua3.sh` nao foi repetido. `surface_gpu_timeouts` (20) e `async_lost` (14) nao subiram na rodada: as esperas esgotadas eram da sonda, nao do uso.

### v0.1.1: energia da tela (pedido do usuario em 17/12: PSR e DC5/DC6)
- **O que ja foi medido nesta placa, no driver da Apple com o WEX** (`~/hackintosh-g15/docs/ROTEIRO-PROXIMOS.md`, 12 e 14/11; bateria, tela parada): sem PSR, PC8 63-66% e 2,0-2,5 W; PSR1, PC8 75-81% e 1,1-1,6 W; PSR1 + DC5 ou DC6 por software, os mesmos 1,14-1,20 W, com `dc5=0 dc6=0`: o DMC nunca entrou. Com o DMC errado, DC5 perdeu o pipe e deu panic.
- **No XeGfx falta um passo antes: os watermarks 1-7.** So o nivel 0 esta ligado e o pacote fica em PC2 (7,5-10 W). O WEX sem PSR chega a PC8 porque o driver da Apple os programa. Que seja so isso no XeGfx e hipotese.
- Tela: RPL-HX, display 12 (ADL-S). Painel: DPCD 070h = 01 (PSR1), 071h = 4a (sem treino do link na saida exigido: nao; tempo de ajuste 55 us). 0x60800 = 00100001, PSR desligado.
- PSR aqui exige avisar a saida antes de cada copia: o quadro e escrito pela CPU na memoria do painel, sem flip, e o hardware nao ve. O i915 escreve CURSURFLIVE (0x700AC) em `intel_psr_flush`. O mesmo vale para quem espera o vblank (a copia segue a varredura) e para o cursor, as trocas de Hz e o brilho.
- Ordem: (1) watermarks, medir; (2) PSR1 com saida forcada, medir e procurar travas; (3) DC5/DC6 so como experimento desligado, com `adls_dmc_ver2_01`: sem ganho medido e com risco de panic.
- 17/12: usuario quer os tres na v0.1.1, DC5/DC6 incluido. **Passo 1 escrito e compilado, falta rodar** (`xifb_wm.h`, `debug.xefb_power`). A conta da igual ao i915 (2,2 milhoes de casos) e aos niveis 0 e 1 que o proprio firmware do G15 gravou; o firmware calculou o nivel 1 e deixou desligado. Latencias desta maquina no i915 (08/12): 3 22 33 33 33 48 101 147 us; todos os niveis cabem, o ultimo com 337 blocos para a tela e 64 para o cursor. Medir: `xegfx-build/testes/energia/niveis.sh`.
- 17/12 17h10: **panic no 1o boot do pacote 20261217-170444, sem relacao com os watermarks** (a chave estava desligada): `idr_preload` do LinuxKPI alocava com a preempcao desligada; so quebra quando a alocacao precisa esperar por memoria. Existe desde o inicio do XeGfx. Corrigido em `xkpi/src/lkpi/linux_idr.c`. No 2o boot o driver leu as latencias certas (3 22 33 33 33 48 101 147, SAGV 20 us) e os 7 niveis cabem.
- **17/12 17h21, watermarks medidos (na tomada): sem ganho.** A chave pegou (os 8 niveis do painel e do cursor no hardware, `status` sem falta de dados), mas PC2 ~90% e ~10 W ligado e desligado; PC3 apareceu uma vez (2,8%). A 1a rodada desligada (11-12 W) e aquecimento, nao diferenca. Os watermarks nao sao o que segura o PC2, ou nao sozinhos.
- **Proximo suspeito: a RTX.** Neste boot ela esta em D0, porta PEG1 no estado 2, `GOFF 0`. Nas medidas de 1,2-2,5 W do WEX ela estava cortada ou parada pelo IOPM. Tambem contam: Bluetooth com a porta USB ativa (estado 2, `PowerOverrideOn`) e o receptor Logitech (nao estava ligado). Teste: `sudo bash g15/pendrive.sh rtx-corta`, na bateria e com o Bluetooth desligado, e `niveis.sh`.
- **17/12 17h32-17h48, RTX cortada pelo pendrive (`GOFF 1`), 4 rodadas de `niveis.sh`** (tomada e bateria, Bluetooth ligado e desligado, 120 e 90 Hz; tela sem defeito relatado): o corte rende ~2,4 W (10,1 -> 7,6; 7,2 na bateria), mas o pacote segue em PC2 ~90%. PC3+ so apareceu com a chave ligada (2,8% de PC3 numa janela; 1,6% de PC3 e 10% de PC6 em outra, com o Bluetooth ligado, segundo o usuario). Duas janelas sao indicio, nao prova, de que os watermarks sao necessarios. Nem a RTX nem o Bluetooth explicam sozinhos.
- O pacote acorda uma vez por quadro (120/s a 120 Hz, 93/s a 90 Hz) e ha ~120 interrupcoes/s da GPU com 30 quadros/s: a interrupcao de vblank fica ligada. No WEX tambem ficava, com PC8, entao nao deve ser o bloqueio.
- **Candidatos novos, do i915:** com o codigo de tela desligado ninguem aplica `CLKREQ_POLICY` bit 1 = 0 (0x101038, Wa_14013723622, display 12: tira o "memory up" forcado) nem `CHICKEN_DCPR_2` 27:24 (0x46434, Wa_14011508470). Chaves 2 e 4 de `debug.xefb_power`; o valor do firmware aparece em `debug.xefb_power_info`. Teste (ainda nao feito): chave em 7 e depois em 0, `testes/bin/pkgc 60` em cada uma, tela parada. Se nada mudar, o proximo suspeito e a porta USB do Bluetooth: 99% do tempo ligada em 20 s neste boot (webcam e AW-ELC 100% suspensos); o LTR do xHCI estava em 45 us e o do SSD em 72 us.
- **17/12 18h02-18h07, pacote 175334, chave 7 x 0 (60 s cada, tomada, RTX cortada, Bluetooth ligado com o G603):** o firmware deixa mesmo `CLKREQ_POLICY` bit 1 ligado e `CHICKEN_DCPR_2` 27:24 zerado, e a chave troca os dois, mas **sem efeito**: PC2 89,5% x 90,6%, nada alem de PC2, 7,8 x 7,7 W. Ficam no codigo, desligados.
- Nas duas medidas ha centenas de `NOT_L1` por segundo (821/s com a chave em 0; com ela em 7 o contador deu a volta e saiu negativo): algum link PCIe/DMI sai do L1 o tempo todo. Com o Claude aberto antes pareciam poucos.
- **Porta USB do Bluetooth 100% ligada** (10 s), webcam e AW-ELC 100% suspensos. O IntelBTPatcher 2.5.4 esta carregado e a politica de ocio esta nas interfaces 0 e 1 (`IdlePolicyMs` 2000), mas o aparelho segue com `PowerOverrideOn` e o IntelBluetoothFirmware aparece em `CurrentPowerState` 0 com `DesiredPowerState` 1. O `lghub_agent` tambem tem o aparelho e as interfaces abertos. Falta comparar com o boot diario.
- As rodadas com o Bluetooth desligado tambem ficaram em PC2, mas sem registro do estado da porta. Proximo teste: Bluetooth desligado, medindo porta e pacote juntos. Porta suspensa e PC2 = nao e o Bluetooth.
- **17/12 18h09, Bluetooth desligado (60 s, tomada, RTX cortada, chave 0):** PC2 91,1%, nada alem de PC2, 7,8 W. `NOT_L1` caiu de ~820 para 121/s, mas o pacote nao desceu. A porta USB do Bluetooth seguiu 100% ligada; isso nao explica o PC2, porque no WEX (10-11/11, tela apagada) o G15 chegou a PC10 com a porta ligada do mesmo jeito e o radio desligado. **Ressalva (apontada pelo usuario): a medida foi com a chave em 0**, ou seja, sem os niveis de espera 1-7, que podem bastar para segurar o PC2. Bluetooth desligado com a chave em 7 ainda nao foi medido, entao ele nao esta descartado. Referencia com a tela acesa: WEX 12/11, sem PSR e sem Bluetooth, PC8 64-66%; PC10 so com a tela apagada.
- Tambem iguais aos dias de PC10 no WEX: LTR do SSD (72 us) e PEG1 (`dll 1`, sem ASPM: registradores congelados com a RTX cortada). Sobra o que muda no boot XeGfx: a tela deixada pelo GOP, a copia dos quadros com a interrupcao de vblank, e o proprio driver da GPU.
- Proximo teste, **com a chave em 7** e o Bluetooth desligado: tela acesa e depois tela apagada (`pmset displaysleepnow`). O WindowServer para de desenhar; o driver nao trata o desligamento da tela, entao o pipe deve continuar varrendo. Mais fundo que PC2 = a copia/vblank segurava. Ainda PC2 = varredura do GOP ou driver da GPU.
- **17/12 18h15-18h18, chave 7, Bluetooth desligado, tomada, RTX cortada (60 s cada):** tela acesa PC2 92,6%, nada alem de PC2, 7,6 W. Com isso, niveis de espera, memory-up/DCPR e Bluetooth, sozinhos ou juntos, nao destravam. Tela apagada: apagou e voltou (pmset 18:16:49 -> 18:18:59), PC2 32,7%, nada mais fundo, 15,6 W; algum nucleo ficou ativo 61% do tempo (causa nao identificada), entao essa medida nao conclui nada.
- Proximo: a mesma medida no boot diario (WEX), para ter referencia de hoje (a ultima com a tela acesa e sem PSR e de 12/11), e ler la os mesmos registradores de tela por `debug.g15reg`. Valores do XeGfx em `testes/energia/regs-xegfx.txt`. O que for diferente vira candidato.
- **Hipoteses do usuario (17/12): sonda de log, IntelHybridCores, PL1 de 157 W.** Conferido neste boot, so leitura:
  - Sondas: `guarda.sh` (so no boot do pendrive) grava dmesg + log do XeGfx + `sync` a cada 5 s durante a 1a hora; `g15.nvmtl-logcopy` olha um arquivo a cada 2 s; o G15.app mantem um `log stream` do tccd. Sujam a medida, mas com a tela acesa havia 5,8% de nucleo ativo e o cache vazio 90% do tempo: os nucleos dormem e o pacote para em PC2 assim mesmo. Nao explicam sozinhas.
  - PL1: 157 W na tomada, 55 W na bateria (`hcpl1=55,157`). A rodada na bateria (17h44) deu o mesmo PC2 ~90%, entao o 157 W nao deve ser. O PL1 nao foi registrado naquela rodada.
  - IntelHybridCores 0.5.0: o modo troca de 2 (tomada) para 4 (bateria) e o PC2 foi igual nos dois. O kext em si nao esta descartado: o ultimo PC8 registrado (04/12) e anterior a 0.4.2 e a 0.5.0.
  - A medida de referencia no WEX cobre HybridCores e PL1 (os mesmos nos dois boots). PC8 la = so restam o XeGfx e a `guarda.sh`. PC2 la = trocar ao vivo `debug.hc_mode=0` e `debug.hc_pl1`.
- **17/12 18h53-18h55, novo boot do pendrive (18:46), HybridCores modo 2 x modo 0 ao vivo** (`testes/energia/hc-185234-modo{2,0}.txt`; 60 s cada, nessa ordem; tomada, RTX cortada, Bluetooth desligado, chave 0, PL1 157 W, Claude fechado, `guarda.sh` ainda rodando). Medido: modo 2 PC2 76,1%, nucleo ativo 20,4%, cache vazio 68,6%, 8,95 W (PP0 3,72); modo 0 PC2 89,1%, nucleo ativo 8,0%, cache vazio 82,4%, 5,66 W (PP0 0,70). Nada alem de PC2 nos dois. O modo 0 nao destrava o PC2. A queda de 3,3 W vem quase toda dos nucleos (PP0 -3,0 W; pacote menos PP0: 5,2 x 5,0 W), e a 1a janela pegou o sistema ainda se acalmando depois do Claude fechar: suposicao, nao da para creditar ao modo. O kext continua carregado, entao nao esta 100% descartado.
- **17/12 18h58, mesmo boot, PL1 no valor da BIOS** (`debug.hc_pl1=off`, efetivo 55 W; `testes/energia/pl1-185748-bios.txt`; 60 s, tomada, RTX cortada, Bluetooth desligado, chave 0, modo 2, Claude fechado, `guarda.sh` ainda rodando; depois voltou para `55,157`, conferido). Medido: PC2 90,0%, nada alem de PC2, nucleo ativo 6,9%, cache vazio 83,9%, 5,53 W (PP0 0,62). O PL1 de 157 W nao segura o PC2: descartado.
- Medido, sem explicacao ainda: neste boot as tres janelas calmas deram 5,5-5,7 W, contra 7,6-7,8 W no boot anterior em condicoes parecidas (tomada, RTX cortada, Bluetooth desligado). O PC2 e o mesmo, entao nao muda a questao principal.
- **17/12 19h02, mesmo boot, `guarda.sh` parada (`sudo pkill`, conferida antes e depois)** (`testes/energia/semguarda-190210.txt`; 60 s, tomada, RTX cortada, Bluetooth desligado, chave 0, modo 2, PL1 157 W, Claude fechado). Medido: PC2 91,8%, nada alem de PC2, nucleo ativo 5,2%, cache vazio 85,8%, GT ativa 0,2%, 5,35 W (PP0 0,49). A `guarda.sh` nao segura o PC2: descartada. Seguem rodando o `log stream` do tccd e o logcopy, que tambem rodam no boot diario.
- Neste boot ficam descartados, um por vez e medidos: modo do HybridCores, PL1 de 157 W e `guarda.sh`. Proximo: referencia no WEX. Cuidado (medido as 14h10): no boot diario o RC6 da UHD para ~78 s depois do boot e a GT fica acordada; com isso o pacote nem chega a PC2 e a referencia nao vale. Conferir `PKG_GT_C0` antes de concluir.
- **17/12 19h06, mesmo boot, tela apagada (`pmset displaysleepnow`, chave 0)** (`testes/energia/telaoff-190544.txt` e `-top.txt`; 60 s, tomada, RTX cortada, Bluetooth desligado, modo 2, `guarda.sh` parada, Claude fechado). O `pmset -g log` confirma a janela toda apagada (19:05:59 -> 19:07:15; medida 19:06:14 + 60 s). Medido: PC2 90,5%, nada alem de PC2, nucleo ativo 6,7%, GT ativa 0,3%, 5,62 W; `top` sem nada acima de 3%. Desta vez os nucleos ficaram parados (a de 18h18, com 61%, nao se repetiu).
  - Conclusao medida: com o WindowServer sem desenhar, sem copia de quadros e com nucleos e GT dormindo, o pacote segue em PC2. A copia dos quadros e o trabalho da GPU nao sao a causa.
  - Suposicao: o driver nao desliga o pipe ao apagar a tela, entao a varredura continua. Sobram a tela em si (pipe ligado, estado deixado pelo GOP) e algo fora da tela.
  - `debug.xefb_power_info` mostrou `vblank mask fffffffe` as 18h50 e `ffffffff` as 19h08 (interrupcao de vblank ora ligada, ora mascarada); o PC2 foi o mesmo, mas o estado durante cada medida nao foi registrado.
- **Pergunta do usuario (17/12 19h10): o PSR e o DC5/DC6 nao seriam o que falta?** Pelo medido no WEX, nao sozinhos: sem PSR houve PC8 64-66% e, com PSR + DC5/DC6, `dc5=0 dc6=0` (o DC nunca entrou) e PC8 75-81%. Mas no WEX havia um DMC carregado (driver da Apple, `0x8F074 = 0x6fc0`, 11/11), e no XeGfx o codigo de tela do i915 esta desligado: suposicao, nao conferida, de que nenhum DMC e carregado. Referencia jkbuha (#87, RPL-P): DMC "necessario, mas nao suficiente".
- Para conferir sem sudo: `debug.xefb_power_info` agora mostra `dmc ssp/htp/prog0`, `dc_state_en` e os contadores DC5/DC6 (commit 690ae0b, so leitura). Pacote `xegfx-build/pacotes/20261217-191440` (v0.1.0-47-g690ae0b): so o XeGfxIntelFB muda em relacao ao 175334 (o XeGfxAccel foi copiado do 175334, porque o de `$XB/kexts` era outro build). NAO instalado. `ssp 0` = DMC nao carregado.
- Achado lateral, sem comparacao: em `regs-xegfx.txt` a tolerancia de latencia agregada do PCH (0x1b54) esta em 5,1 us (snoop), menor que a de qualquer aparelho listado. Nao ha leitura disso no WEX.
- 17/12 19h25, pedido do usuario: `instalar.sh instalar` agora tambem roda no boot do pendrive com `sudo PENDRIVE=1` (avisa que a colecao auxiliar e a do boot diario). Sem a variavel, a trava de 16/12 continua. Assim, kexts novos pedem so um reinicio pelo pendrive.
- 17/12 19h17: pacote 20261217-191440 instalado pelo usuario no boot do pendrive (`PENDRIVE=1`, 1o uso): colecao conferida, 16 kexts, os do dia a dia continuam. Falta reiniciar e ler `debug.xefb_power_info`; o boot normal ainda nao foi conferido com essa colecao.
- **17/12 19h21, boot do pendrive com o 191440: DMC NAO carregado (medido).** `debug.xefb_power_info`: `dmc ssp 00000000 htp 00000000 prog0 0c004040 dc_state_en 00000000 dc5 0 dc6 0`. No WEX (11/11) o driver da Apple deixava `0x8F074 = 0x6fc0`. A 1a palavra do programa (`0c004040`) e resto, nao um DMC rodando (SSP e HTP zerados). Suposicao ainda nao provada: sem DMC o pacote nao passa de PC2.
- Proximo: carregar o `adls_dmc_ver2_01` no XeGfxIntelFB com o DC desligado e medir `pkgc 60`. Ja foi feito ao vivo no WEX em 12/11 (`debug.g15dmc=1`, `kern_xe.cpp:3850`): tela normal, sem panic. Usar a mesma sequencia do `intel_dmc_load_program`.
- **17/12 19h30, carga do DMC no XeGfxIntelFB (bit 3 de `debug.xefb_power`, commit 1d6acd2), compilada, NAO testada.** Igual ao `intel_dmc_load_program`: tratadores de evento desligados, programa principal gravado em 0x80000 e lido de volta, lista de MMIO do firmware (SSP 0x86fc0, 3 tratadores), `DC_STATE_DEBUG` |= 3; DC5/DC6 continuam desligados. Recusa se `DC_STATE_EN` tiver DC ligado. Desligar o bit desliga os tratadores (`intel_dmc_disable_program`); o `DC_STATE_DEBUG` fica, como no i915. Generico: tabela de firmware por GPU, por enquanto so ADL-S/RPL-S (`adls_dmc_ver2_01`, v2.1); em outra GPU o bit e recusado. `dmc/gen_dmc.py` le qualquer DMC do i915 e ja aplica a regra do i915 para ADL-S (evento VBLANK_A desligado). Fica de fora o programa do DMC do pipe A, que o i915 grava com os eventos desligados (inativo).
  - Conferido: o 1o valor do programa gerado (`0c004040`) e o que o hardware ja tem em 0x80000 neste boot. Suposicao: o firmware da placa deixa o programa na RAM do DMC, mas sem SSP nem tratadores, ou seja, parado.
  - **Achado lateral (WEX, nao mexido):** o array que o WEX carregou em 12/11 (`kern_g15_adls_dmc.hpp`, `debug.g15dmc=1`) esta deslocado 48 palavras: comeca no fim do cabecalho do firmware e perde as 48 ultimas do programa. O DMC "carregado" naquele dia nao era o programa certo; pode explicar o `dc5=0`. So registro.
  - Pacote `xegfx-build/pacotes/20261217-192650` (v0.1.0-52-g1d6acd2): so o XeGfxIntelFB muda em relacao ao 191440. NAO instalado. Volta: 191440 (ou 175334).
- 17/12 19h28: pacote 20261217-192650 (DMC, bit 3) instalado pelo usuario com PENDRIVE=1; colecao conferida. Falta reiniciar e rodar o teste dmc-*-chave{0,8}.
- **17/12 19h31-19h33, boot novo (19h28) com o 192650, DMC desligado x ligado** (`testes/energia/dmc-193104-chave{0,8}.txt`; 60 s cada, nessa ordem; tomada, RTX cortada, Bluetooth desligado, `guarda.sh` parada, Claude fechado). A carga funcionou: `load 0`, `ssp 00086fc0 htp 01a40188`, tela sem defeito relatado. Medido: chave 0 PC2 86,4%, nucleo ativo 10,8%, 8,58 W (PP0 1,21); chave 8 PC2 93,2%, nucleo ativo 4,8%, 7,52 W (PP0 0,26). Nada alem de PC2 nos dois; pacote menos PP0 7,4 x 7,3 W. **O DMC carregado, sozinho, nao destrava o PC2.** `NOT_L1` subiu de 1416 para 8697 na janela com o DMC (sem explicacao).
  - Medido, sem explicacao: o resto do pacote (sem os nucleos) varia por boot, ~5,0 W no boot das 18h46 e ~7,3 W neste, nas mesmas condicoes.
  - Proximo: tudo que o i915 faz junto (chave 15 = niveis 1-7 + memory-up + DCPR + DMC), ao vivo.
- **17/12 19h36, mesmo boot, chave 15 (niveis 1-7 + memory-up + DCPR + DMC, tudo o que o i915 deixa na tela)** (`testes/energia/dmc-193601-chave15.txt`; 60 s, mesmas condicoes). Conferido no hardware: os 8 niveis do plano e do cursor, `clkreq 0`, `dcpr 0f000016`, DMC carregado. Medido: PC2 89,3%, nada alem de PC2, nucleo ativo 7,7%, 8,11 W (PP0 0,89; resto 7,2 W). **Nem tudo junto destrava o PC2.** Ficam descartados os ajustes de tela que o i915 faz fora do PSR/DC, sozinhos e juntos.
- **LTR agregado do PCH (0x1b54), corrigindo a nota de 19h15:** 5 leituras seguidas as 19h38 (`pcielinks pmc`): 5,1 us so na 1a, com o SSD (SOUTHPORT_G 71,7 us) exigindo; nas outras 4, SSD sem exigencia e agregado sem limite. No WEX (10/11) variava do mesmo jeito (36,9 us a 17 ms). Nao e uma trava fixa; o 5,1 us de `regs-xegfx.txt` foi um instante de disco.
- Proximo: modo manual do pendrive (sem o driver), conferindo `PKG_GT_C0`. Separa o driver (XeGfx/i915/GuC) do resto do boot do pendrive (EFI, tela deixada pelo GOP).
- **17/12 19h51, pendrive no modo MANUAL (sem driver: XeGfx carregado mas no estagio 0, "i915 not attached"; XeGfxIntelFB nao carregou, tela so do GOP)** (`testes/energia/manual-195131.txt`; 60 s depois de 60 s parado; tomada, RTX cortada, Bluetooth desligado, `guarda.sh` parada, Claude fechado). Medido: PC2 85,7%, nada alem de PC2, nucleo ativo 12,9%, **GT ativa 0** (nem aparece no `pkgc`), 9,16 W (PP0 1,97; resto 7,2 W). Entradas em C0 ~5600 (contador de 16 bits deu a volta), menos que com o driver (~9000-10000), sem o vblank.
  - **Conclusao medida: sem driver nenhum e com a GT dormindo o pacote tambem para em PC2. A causa NAO e o XeGfx (i915, GuC, copia, vblank) nem o XeGfxIntelFB.** Esta no que e comum aos dois modos do pendrive e diferente do boot diario: a EFI do pendrive (device-id falso `ffff`, `-nvoff`, RTX cortada pela SSDT) e a tela deixada como o GOP a ligou, sem nenhum driver de tela da Apple ou do i915 tendo feito a inicializacao dele.
  - Suposicao: algo que o driver da Apple (e o i915 na inicializacao da tela) faz e nem o firmware nem o XeGfxIntelFB fazem segura o pacote. Os ajustes ja testados (niveis 1-7, memory-up, DCPR, DMC) nao sao. Candidatos nao testados: conversa com o pcode na inicializacao da tela (SAGV/QGV, CDCLK), poços de energia e DBUF/MBUS como o GOP deixou.
- **17/12 19h58, comparacao de registradores com o WEX (escolha do usuario).** `debug.xefb_reg` no XeGfxIntelFB (so leitura, igual ao `debug.g15reg` do WEX; commit 5a87ca7) e `g15/medir/regs.sh` (91 registradores de tela e energia: poços, DC, CDCLK, DBUF/MBUS, ARB, interrupcoes, pipe/plano/WM, PSR, DMC, PCH, painel; `regs.sh compara a b` lista so o que difere). Pacote `xegfx-build/pacotes/20261217-195803` (v0.1.0-58-g5a87ca7): so o XeGfxIntelFB muda. NAO instalado. Passos: instalar, ler no boot diario (`testes/energia/regs-wex.txt`), ler no boot do pendrive com a chave 0 (`regs-xe.txt`), comparar.
- 17/12 19h59: pacote 20261217-195803 (xefb_reg) instalado com PENDRIVE=1, no boot do modo manual (por isso o XeGfxIntelFB nao aparece em carregados). Proximo: regs.sh no boot diario.
- **17/12 20h04-20h10, registradores de tela: WEX x XeGfx (chave 0)** (`testes/energia/regs-wex.txt` e `regs-xe.txt`, `regs.sh compara`). 43 de 91 diferem. Medido, o que importa:
  - **Pocos de energia:** `PWR_WELL_CTL_DRIVER` WEX `00000003` (so o poco 1) x XeGfx `000000ff` (pocos 1-4 pedidos e ligados). `FUSE_STATUS` confirma: WEX so PG0/PG1, XeGfx PG0-PG4. `BIOS` e `DEBUG` sem pedido nos dois; `KVMR` `40000000` so no XeGfx.
  - **DBUF:** fatia 1 desligada no WEX (`DBUF_CTL_S1 0`) e ligada no XeGfx (`c060c000`); o plano do XeGfx esta na fatia 1 (`PLANE_BUF 07b70400`, blocos 0x400-0x7b7), o da Apple na 0 (`03ff0028`).
  - CDCLK: WEX 652,8 MHz (`00380518`), XeGfx/GOP 172,8 MHz (`00380158`); menor no XeGfx, nao deve segurar.
  - Esperadas (nao sao causa): PSR ligado no WEX, watermarks, DMC da Apple, `DC_STATE_DEBUG 2`, interrupcoes de hotplug, escalador e `PIPE_MISC`.
  - Nenhum codigo do XeGfx grava os pocos nem o DBUF: foi o GOP que deixou assim, o que tambem explica o PC2 no modo manual. Kexts NV no boot do pendrive: so NMXAudio e NVRMAGDC (o NVRM nao carrega; a sonda da NullMoth nao roda).
- **Suspeita principal (suposicao): pocos 2-4 ligados.** Bit 4 de `debug.xefb_power` (commit 8dab837): solta os pedidos dos pocos 2-5 do ultimo para o primeiro, como o `hsw_power_well_disable`, so com os pipes B-D desligados; limpar o bit pede de novo, na ordem, com as esperas de fusivel do `hsw_power_well_enable`. Risco: o audio da tela (HDMI/DP da UHD) fica no poco 3. Pacote `xegfx-build/pacotes/20261217-201220` (v0.1.0-61-g8dab837), NAO instalado. Se nao bastar, o passo seguinte e mover o plano para a fatia 0 e desligar a fatia 1 do DBUF.
- 17/12 20h19: pacote 20261217-201220 (bit 4, pocos) instalado com PENDRIVE=1. Falta reiniciar e rodar pocos-*-chave{0,16}.
- **17/12 20h24-20h26, pocos 2-5 soltos (chave 16)** (`testes/energia/pocos-202414-chave{0,16}.txt`; 60 s cada; tomada, RTX cortada, Bluetooth desligado, `guarda.sh` parada, Claude fechado). O bit funcionou: `driver 00000003`, `fuse 8c000000`, iguais ao WEX; tela sem defeito relatado. Medido: chave 0 PC2 92,6%, 7,62 W; chave 16 PC2 93,1%, 7,41 W. Nada alem de PC2. **Os pocos 2-4 custam ~0,2 W, mas nao seguram o PC2.** VGA ja estava desligado (`VGACNTRL 80002900`).
- **ACHADO (medido, 20h30): o macOS limita a latencia de barramento a 10 us.** `machdep.xcpm.maxbusdelay = 10000` fixo (20 leituras em 10 s; `mbd_applications 15`, `mbd_relaxations 14`: preso desde o boot). Com 10 us o XCPM nao deixa o pacote passar de PC2 (PC6/PC8 saem em centenas de us). Isso bate com os contadores: no XeGfx `C2_ENTRANCE = C0_ENTRANCE` (o pacote nem tenta descer), no WEX com PC10 (21/11) havia ~5 entradas em C2 por C0.
  - Quem pede: `IOPlatformMaxBusDelay = (10000, 0x10000038d)` = `XHCI@14` (USB do PCH), via `requireMaxBusStall`.
  - No XHCI so o Bluetooth esta acordado (estado 2-3, `PowerOverrideOn=Yes`); webcam e AW-ELC suspensos. O `lghub_agent` (Logitech G HUB, pid 1024) tem 3 conexoes abertas no controlador Bluetooth USB, alem do `bluetoothd`.
  - Suposicao: o G HUB mantem o aparelho Bluetooth aberto e acordado, e o xHCI segura os 10 us enquanto isso. Explica o PC2 no modo manual e com o Bluetooth "desligado" (o radio desliga, o aparelho USB nao). Falta o teste: fechar o G HUB e ver `maxbusdelay` e o `pkgc`. Falta tambem ler `maxbusdelay` no boot diario.
- **17/12 20h37, G HUB fechado** (`testes/energia/ghub-203648.txt`; 60 s, mesmas condicoes). `killall lghub_agent lghub_system_tray` funcionou (nao voltaram; so o `lghub_updater` ficou). Medido: `maxbusdelay` continua `10000` antes, depois e no fim, ainda pedido pelo `XHCI@14`; PC2 93,1%, 7,39 W, nada mais fundo. O Bluetooth USB continua acordado (`PowerOverrideOn`, estado 2), agora so com o `bluetoothd` conectado. **O G HUB nao e a causa.**
  - Ainda nao se sabe se o limite de 10 us e a causa do PC2 (suposicao). Falta ler `machdep.xcpm.maxbusdelay` e `IOPlatformMaxBusDelay` no boot diario: se la for 10000 tambem, o limite nao explica a diferenca.
- **17/12 20h50, o ocio do Bluetooth USB NAO esta agindo neste boot (medido).** `tools/macos-usb-portas.sh 10`: porta do BT (`@14e00000`) **ligada 100%, suspensa 0%**; webcam, AW-ELC e porta vazia suspensas 100%. 40 leituras do aparelho: sempre `CurrentPowerState 2`, `PowerOverrideOn`. IntelBluetoothFirmware/IntelBTPatcher 2.5.4 carregados, mesmo binario da EFI diaria (UUID `A613214F`, igual ao backup EFI-20261209); sem `ibtidle` nos boot-args (padrao 2000 ms). No WEX, com o ocio funcionando, a porta ficava ~50% suspensa (22/11).
  - A assinatura bate com o WEX de 14/11 **antes** do BtIdle: PC2, ~7,6 W; depois dele PC8 75-80%, 1,3-1,7 W. E tambem com o `XHCI@14` pedindo 10 us de atraso de barramento.
  - Suposicao: o gancho do IntelBTPatcher (`copyPipe`, liga a politica de ocio quando o `bluetoothd` abre os canais) nao pegou neste boot, ou os canais foram abertos antes dele. Teste: ligar e desligar o BT (o `bluetoothd` reabre os canais) e medir as portas de novo.
- **17/12 20h55, depois de ligar e desligar o BT (medido):** porta do BT ainda **ligada 100%** (15 s), aparelho em `PowerOverrideOn`, estado 2. Mas o limite de barramento **sumiu**: `maxbusdelay 4294967295`, `IOPlatformMaxBusDelay (ffff..., 0)` (ninguem pede). Ou seja, o `XHCI@14` pedia os 10 us por outro motivo, que o liga-desliga desfez, e o ocio do BT continua sem agir. Olhada de 10 s com o Claude aberto: ainda so PC2 (C0 40%, nao vale). Falta o `pkgc 60` limpo.
- **17/12 20h46, sem o limite de 10 us** (`testes/energia/semlimite-204627.txt`; 60 s, Claude fechado, BT desligado, tomada). `maxbusdelay` livre no comeco e no fim. Medido: **PC2 93,5%, 5,06 W**, nucleos 4,0%, GT 0,2%; nada mais fundo. Quebras: `LATENCY` 5628, `VCODE_BUSY` 18301, `SNOOP_TIMER` 1903, `NOT_L1` so 87. **O limite de 10 us nao e a trava.** Porta do BT ainda ligada 100%.
- **20h55, o ocio do BT esta configurado, mas a porta nao dorme (medido):** o IntelBTPatcher carregado e o build com o ocio (UUID `C826DAC2`, igual a `kexts/out/ibt` e a EFI publica; o backup EFI-20261209 tem outro, `962948BA`, sem `copyPipe`) e marcou as duas interfaces com `IdlePolicyMs = 2000`. Mesmo assim o aparelho fica em `PowerOverrideOn`, estado 2, porta 100% ligada. O `bluetoothd` tem 3 clientes de aparelho (`AppleUSBHostDeviceUserClient`; era 1 antes do liga-desliga) e nenhum de interface.
  - Nao se sabe se no boot diario de hoje a porta do BT suspende: a ultima leitura e de 22/11 (G15PM BtIdle, ~50% suspensa). Proximo: ler as portas, o `maxbusdelay` e o `pkgc` no boot diario.
- **17/12 21h05, ocio do BT da PR (IntelBTPatcher 2.5.4):** foi testado uma vez, em 05/12 no pendrive, **com o BT LIGADO** (porta suspensa, 1,8-2,0 W, C10 46-66%, ROTEIRO-PROXIMOS linha 799). Com o BT DESLIGADO nunca foi medido. O BtIdle antigo do G15PM (14/11) tirava o IntelBluetoothFirmware da arvore de energia (PMstop); a PR so muda o estado "ligado" dele para kIOPMLowPower. Hoje (BT desligado) ele esta no estado 0 (`CurrentPowerState 0`, desejado 1), cuja exigencia de energia e 0, sem kIOPMLowPower: suposicao, isso desliga o idle suspend (IOUSBHostFamily.h) e explica o `PowerOverrideOn`. Webcam e AW-ELC, que dormem, nao tem `PowerOverrideOn`. Teste: ligar o BT e medir as portas.
- **17/12 21h10, BT LIGADO (medido):** porta do BT continua **ligada 100%** (15 s), aparelho `PowerOverrideOn`, IntelBluetoothFirmware ainda no estado 0 (desejado 1), `IdlePolicyMs 2000` nas duas interfaces, agora com 2 clientes de interface do `bluetoothd` e 4 de aparelho (sobem a cada liga-desliga). **Neste boot o ocio da PR nao funciona nem com o BT ligado**, ao contrario de 05/12 (pendrive G15OC, `tools/macos-pendrive-ibt.sh`). A causa da diferenca nao foi achada. Proximo (suposicao): tirar o IntelBluetoothFirmware da arvore de energia (`PMstop`), como o BtIdle de 14/11 que funcionou, por um controle ao vivo num build de teste do fork.
- **17/12 21h40, USBIdle 0.1.0 escrito** (`~/USBIdle`, commit b02c9ff, so local): kext generico, sem Lilu e sem gancho, que liga a politica de ocio nas interfaces e nos canais IN de interrupcao/bulk dos aparelhos listados e, com `pm`, tira os drivers que nao sao interface da arvore de energia (`PMstop`, como o BtIdle de 14/11). Regras `vid:pid[:ms][:pm][:cNN]` no Info.plist, no boot-arg `usbidle=` ou ao vivo por `sudo sysctl debug.usbidle_add=`; `debug.usbidle_info` lista regras e o estado de energia de cada aparelho USB. Os metodos do IOUSBHost sao chamados pelo simbolo exportado (nao pela vtable do SDK); `kmutil libraries` resolve tudo no IOUSBHostFamily do 26.6. Compila sem avisos; NAO carregado ainda. Instalacao so no G15XEGFX: `tools/macos-pendrive-usbidle.sh` (hackintosh-g15). Teste planejado: `8087:0026:2000` (so politica) e depois `:pm`, medindo as portas e o `pkgc`.
- **17/12 21h06, boot sem Metal (medido):** o XeGfx recusou o boot nativo (`debug.xegfx_stage 0`, XeGfxAccel nao carregou, `Device ID 0xffff`) porque sobrou `xegfx-boot-starts=1` na NVRAM: no boot das 20h22 a `guarda.sh` foi parada (`pkill`, 20h24) antes dos 3 min que confirmam o boot e apagam o contador. **Nao foi o USBIdle**, que carregou normal (0.1.0, sem regras; `debug.usbidle_info` lista webcam e AW-ELC suspensos, BT 8087:0026 e o pendrive ligados). Licao: so parar a `guarda.sh` depois do "CONFIRMADO" na `guarda.log`. Para voltar: `sudo bash g15/pendrive.sh nativo` (apaga o contador) e reiniciar.
- **17/12 21h15, USBIdle 0.1.0 no boot sem driver (medido):** `sysctl debug.usbidle_add=8087:0026:2000` achou o BT, mas `interfaces 0/0`: erro meu, o laco dos filhos parava no primeiro que nao era interface (o IntelBluetoothFirmware vem antes). Porta do BT 100% ligada, limite de barramento 10 us de volta neste boot. **0.1.1 corrigida** (`~/USBIdle` 65a1c0c, `kmutil libraries` ok), falta instalar no pendrive. Tambem: o proprio pendrive (DataTraveler 0930:6545, porta `@14a00000`) esta 100% ligado quando conectado; nas medidas anteriores a porta estava vazia. Medir sempre com o pendrive ejetado e tirado.
- **17/12 21h20, USBIdle 0.1.1, boot nativo confirmado (21h16), guarda parada, pendrive tirado, BT desligado (medido):** `8087:0026:2000` agora alcanca as 2 interfaces e os 2 canais IN, mas o `setIdlePolicy` devolve `0xe00002d8` (kIOReturnNotReady) nos quatro. Porta do BT 100% ligada, `PowerOverrideOn`, limite de barramento 10 us. Quem abriu as interfaces do BT neste boot foi o **`lghub_agent`** (G HUB: 2 `AppleUSBHostInterfaceUserClient`), alem de 1 cliente de aparelho do `bluetoothd` e 1 do `lghub_agent`; elas ja tem `IdlePolicyMs 2000` (do IntelBTPatcher, quando o G HUB pegou os canais). Suposicao: o NotReady vem de a interface estar aberta por outro cliente. Proximo: `:pm` (IntelBluetoothFirmware fora da arvore de energia).
- **17/12 21h25, G HUB fechado (medido):** interfaces do BT sem cliente (so 1 cliente de aparelho do `bluetoothd`), `IdlePolicyMs 2000` mantido; porta ainda **100% ligada**, `PowerOverrideOn`, limite 10 us. O G HUB nao e o que prende.
- **17/12 21h28, `:pm` com o BT desligado (medido):** IntelBluetoothFirmware fora da arvore de energia (`USBIdlePMStop`, aparelho sem `ChildrenPowerState`), mas a porta continua **100% ligada**, `PowerOverrideOn`, limite 10 us. Em 14/11 o mesmo conjunto (politica + PMstop) funcionou com o BT LIGADO. Proximo: ligar o BT.
- **17/12 21h32, BT LIGADO depois do `:pm` (medido):** `bluetoothd` abriu as 2 interfaces (`IdlePolicyMs 2000`), IntelBluetoothFirmware fora da arvore. Logo ao ligar a porta suspendeu 5% em 20 s; assentado, **100% ligada em 30 s**, `PowerOverrideOn` mantido; limite de barramento livre (4294967295) com o BT ligado. Politica + PMstop (o conjunto de 14/11) **nao basta neste boot**. Historico (ROTEIRO-PROXIMOS 10/11 22:55): o `PowerOverrideOn` do BT vem do proprio IOUSBHostFamily pelo trafego; em 10/11 havia varredura LE continua (CBDaemon). Suposicao: algo gera trafego constante no BT hoje. O teste que decide se o BT segura o PC2 e tirar o aparelho do USB (SSDT-BTRK + G15Fan BtReset).
- **17/12 21h40, mouse G603 (BT LE) desligado, BT ligado, depois do `:pm` (medido):** porta do BT **suspensa 99%** em 30 s (1 remote wake); na janela logo apos desligar, 6%. Com o mouse conectado ficava 100% ligada. Limite de barramento livre. Olhada de 10 s com o Claude aberto: so PC2, mas C0 40% (nao vale). Falta o `pkgc 60` limpo nesta condicao e repetir com o BT desligado.
- **17/12 21h29, pkgc 60 com BT ligado, mouse desligado** (`testes/energia/btdorme-212852.txt`, Claude fechado): PC2 94,0%, 6,77 W, nada mais fundo; limite de barramento livre. Mas a porta do BT, medida DEPOIS do pkgc, estava 98% ligada (nao sei como ficou durante). Inconclusivo: falta medir a porta ao mesmo tempo que o pkgc.
- **17/12 21h33, porta e pkgc juntos** (`testes/energia/btdorme2-213218*`; BT ligado, nada conectado: G603 e FN-GB10 pareados e desligados): porta do BT **99% ligada nos 60 s**; PC2 93,6%, 7,45 W. Os 99% suspensos de 21h40 foram uma janela curta. Suposicao: o `bluetoothd` gera trafego (reconexao dos pareados ou varredura LE, como em 10/11). Ainda inconclusivo se o BT segura o PC2; o teste que decide e o SSDT-BTRK (aparelho fora do USB).
- **17/12 21h40, G15.app/G15PM/G15Fan x Bluetooth (lido no codigo):** nada mexe no BT. G15.app (pid 777, `--daemon`): HID e USB so do AW-ELC (187c:0551); sem CoreBluetooth/IOBluetooth; do BT so acompanha negacoes do TCC no `log stream` (o `NSBluetoothAlwaysUsageDescription` do build.sh e sobra do painel tirado em 14/11). G15PM `kern_usbidle`: so receptor Logitech, AW-ELC e webcam (mascara 5), nunca 8087. G15Fan: `BtReset` so quando pedido e so com o SSDT-BTRK. Quem abriu o BT por fora hoje foi o G HUB (`lghub_agent`), e fecha-lo nao soltou a porta.
- **17/12 21h45, G HUB desinstalado pelo usuario (medido):** nenhum processo `lghub`; o BT so tem clientes do `bluetoothd`. BT ligado, nada conectado: porta **100% ligada** em 30 s; limite de barramento livre. A desinstalacao nao mudou a porta neste boot (o efeito no proximo boot, sem o G HUB abrindo as interfaces, fica para ver).
- **17/12 21h55, fone e mouse desemparelhados, BT ligado (medido):** porta ainda **100% ligada** (30 s). `bluetoothd` em **varredura LE continua**: 30 ms a cada 300 ms, ~21 reinicios/min, 3-4 agentes: `bluetoothd-central` (2-3, proximidade/Continuidade; FindMy "NotOptedIn" consultado) e `locationd-central` (Servicos de Localizacao). Cada anuncio recebido vira evento HCI no USB e mantem o aparelho acordado (o mesmo de 10/11 22:55). Obs.: `log` no shell e uma funcao do perfil; usar `/usr/bin/log`.
- **17/12 21h47, AirDrop e Handoff desligados (medido):** porta do BT 94% ligada / 5% suspensa (30 s). Varredura LE segue com 3 pedidos: `bluetoothd-central-167-4` (FindMy "NotOptedIn" consultado ~180x em 5 min), `locationd-central` (Servicos de Localizacao, o usuario mantem: usa Wi-Fi) e `CBDaemon` (Sharing). Desligar AirDrop/Handoff tirou 1 pedido (`bluetoothd-central-167-7`) e nao soltou a porta.
- **17/12 21h50, BT DESLIGADO depois do `:pm` (medido):** varredura LE parou (0 mensagens `Server.LE.Scan` em 25 s), interfaces do BT sem cliente; so 2 clientes de aparelho do `bluetoothd`. Mesmo assim a porta fica **100% ligada** (30 s), `PowerOverrideOn`. No WEX em 10/11 22:20, com o BT desligado, o NOT_L1 caia de ~1300/s para ~80/s e aparecia PC3 36% (a porta dormia). Suposicao: hoje o `bluetoothd` segura o aparelho aberto mesmo desligado. O teste que decide e o SSDT-BTRK.
- **17/12 22h00, objetivo corrigido pelo usuario:** ele usa o BT LIGADO, com o mouse G603 (sem o receptor), e a politica antiga deixava o pacote sair do PC2 assim (05/12: 1,8-2,0 W, C10 46-66%). macOS 26.7.3 desde 15/11 (sem atualizacao depois de 05/12). Hoje, no boot do XeGfx, a porta do BT fica 94-100% ligada com o BT ligado (varredura LE continua + mouse). Falta saber se no boot diario (WEX) ela ainda dorme: se sim, a diferenca esta no boot do pendrive; se nao, algo mudou no sistema desde 05/12.
- **17/12 21h58, BOOT DIARIO (WEX), BT ligado, nada pareado, sem G HUB (medido):** porta do BT **100% ligada** (30 s), `PowerOverrideOn`, `IdlePolicyMs 2000` nas 2 interfaces (IntelBTPatcher C826DAC2, o mesmo do pendrive), IntelBluetoothFirmware no estado 0; webcam e AW-ELC suspensos. Mesma varredura LE: `bluetoothd-central`, `locationd-central`, `CBDaemon`. **Nao e do boot do XeGfx: e geral**, algo mudou no sistema desde 05/12 (macOS igual, 26.7.3 desde 15/11). Suposicao: a varredura reinicia a cada ~3 s (21/min) e o ocio de 2000 ms quase nunca se completa.
- **17/12 22h00-22h02, BOOT DIARIO (WEX), `tools/macos-medir-pacote.sh` (medido):** BT ligado (`wex-btligado-215928`): **nenhuma residencia de pacote** (nem PC2), **GT ativa 100%**, nucleos 11%, 9,71 W; porta do BT 96% ligada. BT desligado (`wex-btligado-220124`): idem, GT 100%, nucleos 6,6%, 7,61 W; porta do BT 100% ligada. No diario de hoje a GT nao dorme (o mesmo das 14h10: RC6 da UHD para depois do boot), entao o WEX **nao serve de referencia hoje** e a comparacao do BT fica so no boot do XeGfx. Nao mexer no WEX/XeGuC (regra).
- **17/12 22h40, filtro de anuncios no chip do BT (escrito, NAO testado):** `bluetoothd` desmontado (`docs/engenharia/bluetoothd.md` no hackintosh-g15): o Intel e `THIRD_PARTY_DONGLE` e nao ganha filtro no chip. Escrito no fork `~/IntelBluetoothFirmware-sf` (ramo scan-filter, 0096205): `debug.ibtscanfilter` 1 = lista de aceitos na varredura passiva, 2 = monitores MSFT dos pareados + filtro, 3 = 2 + Apple perto; desligado por padrao. Kext em `kexts/out/ibt-sf` (10a7a2a4); pendrive: `tools/macos-pendrive-ibtsf.sh`.
- **17/12 23h, 4 repositorios lidos (pelo codigo, sem testar):** brkbrlz16/IntelBTIdle (16/12, base na nossa PR #3) explica a porta ligada com o BT DESLIGADO: o `bluetoothd` fecha as interfaces e o macOS ignora a politica de ocio de interface sem dono; ele abre as interfaces enquanto livres e devolve na hora (ganchos `IOUSBHostInterface::copyPipe/open/close`); medido la: BT desligado ~99% suspenso, BT ligado quase sempre acordado pela varredura (o que o nosso filtro ataca). laguillo/IntelBTUnified: junta IBF+Patcher+BlueToolFixup, sem ocio nem filtro; pede as NVRAM `bluetoothExternalDongleFailed`/`bluetoothInternalControllerInfo`. jkbuha/BE201Bluetooth: transporte PCIe do BE201 so no Ventura (nao serve ao AX201 USB). aleelmaitro: so guia.
- **17/12 23h20, segurador de interfaces no fork (escrito, NAO testado):** ramo scan-filter f9a51c4, abordagem do IntelBTIdle: driver casado nas interfaces do BT Intel abre as livres (BT desligado) e devolve na hora; desvios `IOUSBHostInterface::open/close` (simbolos conferidos no KC do 26.7.3). Ligado por padrao junto com o ocio; `debug.ibthold`/`debug.ibthold_info`; `-ibtnohold`. Kext `kexts/out/ibt-sf` 9e3787ad.
- **17/12 23h55, 1o boot com o IntelBTPatcher sf (medido): USB TRAVADO.** O Bluetooth nao apareceu (IntelBluetoothFirmware nem carregou, `Chipset: BCM_4350C2`), pendrive novo nao foi reconhecido, `ioreg -p IOUSB` preso em estado U; o segurador nem chegou a casar (probes 0). Causa provavel (codigo): o gancho de `deviceRequest` (todos os aparelhos USB) chamava `getDeviceDescriptor()` dentro de cada pedido, inclusive na enumeracao. Corrigido no fork 72433ce (compara com o aparelho do pipe de interrupcao e so pedidos de classe OUT); kext 6213d937 (md5). Volta: boot diario + `macos-pendrive-ibtsf.sh voltar`.
- **18/12 00h02, 2o boot com o IntelBTPatcher sf 6213d937 (medido):** USB normal, BT ligado (`THIRD_PARTY_DONGLE`, IntelBluetoothFirmware carregado). Segurador: rotas ok, casou nas 2 interfaces, abriu 3x e devolveu 2x ao `bluetoothd` (sem travar), segura a interface 1 (que o `bluetoothd` nao abriu); `IdlePolicyMs 2000` nas duas. Filtro em modo 0.
- **18/12 00h05, BT DESLIGADO com o segurador (medido):** o segurador abriu as 2 interfaces (held 0x3) quando o `bluetoothd` as fechou; porta do BT **97% suspensa** em 30 s (ontem, sem ele: 100% ligada); limite de barramento livre. A guarda ainda rodava (antes do CONFIRMADO).
- **18/12 00h07, pacote com BT DESLIGADO + segurador (medido, `xegfx-btoff-segurador-000655`, tomada, Claude fechado):** todas as portas USB 100% suspensas, e mesmo assim **PC2 90,9%**, nada mais fundo; IA C0 6,0%, GT C0 0,2%, LLC vazio 85%; **pacote 5,45 W** (antes ~7,4-7,6 W: -2 W). LTR por IP no PMC (so leitura, `macos-pcielinks.c pmc`): XHCI exige 317 us mesmo com as portas suspensas, SOUTHPORT_G (NVMe) 71,7 us (as vezes 512 us), CNV 3,2 ms, SOUTHPORT_F 2,9 ms, LTR_IGNORE 0 — os mesmos valores do WEX em 10/11, quando ele chegava a PC10 com os nucleos quietos. Suposicao: o LTR sozinho nao explica o PC2; os contadores de causa de saida dao a volta (16 bits) e nao servem para comparar.
- **18/12 00h12-00h17, LTR_IGNORE A/B do USB+SSD (0x800010, liberado pelo usuario; `tools/macos-ltrign-ab.sh`, `testes/energia/ltrign-*`; BT desligado com o segurador, tomada, Claude fechado).** Medido: ignorado PC2 92,6% / 92,5% (5,23 / 5,21 W); base PC2 67,1% (rodada com nucleos 30% ativos, 8,47 W, descartada) / 93,0% (5,14 W). Nada alem de PC2 em nenhuma. LTR_IGNORE conferido no PMC durante (0x800010) e devolvido a 0. **Conclusao: o LTR do USB e do SSD nao segura o pacote no XeGfx.** Tambem conferido (so leitura): PEG1 `dll 1` sem ASPM, igual aos dias de PC10 do WEX; marcas d agua com a chave 0 so no nivel 0 (ja testados os 8 niveis na chave 15, sem efeito). Proximo da fila: DBUF (plano na fatia 0, fatia 1 desligada), depois a conversa com o pcode (SAGV/QGV).
- **18/12 00h25, bit 5 de `debug.xefb_power` (DBUF; commit 8ab8039), compilado, NAO testado.** RPL-S = display 12, DBUF de 2048 blocos em 2 fatias de 1024 (i915 `XE_D_DISPLAY`); o GOP pos plano e cursor na fatia 2 (0x400-0x7ff) com as duas ligadas; o WEX/Apple usa so a fatia 1 (0x28-0x3ff) e desliga a 2. O bit desce plano e cursor 1024 blocos no mesmo quadro (faixas sem sobreposicao), espera 2 quadros e desliga a fatia 2 (como `gen9_dbuf_slice_set`); limpar o bit religa e devolve. So ao vivo, so com o cursor ja alocado e os pipes B-D desligados. Pacote `xegfx-build/pacotes/20261218-dbuf` = 201220 com so o XeGfxIntelFB novo (o `empacotar.sh` de 002252 pegou um XeGfxAccel mais antigo da pasta de build, UUID BE4B8DCF x 10D89BFD do 201220: nao usar o 002252).
- **18/12 00h30-00h33, chave 32 (DBUF so na fatia 1, fatia 2 desligada; conferido: buf `03b70000`/`03ff03b8`, `DBUF_CTL_S1 0060c000`, pipe sem falta de dados)** (`testes/energia/xegfx-dbuf32-*`; BT desligado com o segurador, tomada, Claude fechado). Medido: 1a rodada com nucleos 13,5% ativos (7,16 W, descartada); 2a **PC2 93,1%, nada alem, 5,20 W** — igual a base (PC2 92-93%, 5,1-5,45 W). **DBUF descartado.** Restam das diferencas com o WEX: CDCLK (172,8 x 652,8 MHz), plano linear (GOP) x em blocos X (Apple), `ARB_CTL2` bit 3, PSR, DMC/DC; e o que nao e tela (HybridCores 0.5.0 nao descarregado; o WEX de hoje tambem nao passa de C0 na GT).
- **18/12 00h36 e 00h47, mesmo boot, chave 32, BT desligado com o segurador (medido, `xegfx-dbuf32-003639` e `-004734`):** sem o HD do Windows conectado: **PC2 93,3%, 5,19 W**; sem Wi-Fi (en0 inativo): **PC2 94,0%, 5,12 W**. Nada alem de PC2 nas duas; portas USB todas 100% suspensas. **HD do Windows e Wi-Fi descartados.** O `-hcoff` ainda nao foi aplicado (pendrive estava fora; boot-args do boot atual com `hcmode=4`).
- **18/12 00h54-00h58, boot com `-hcoff` (IntelHybridCores 0.5.0 carregado, tudo desligado: sem `debug.hc_*`)** (`testes/energia/xegfx-hcoff-*`; DBUF como o GOP deixou, BT desligado com o segurador, tomada, Claude fechado). Medido: PC2 89,6% (5,97 W, nucleos 7,7%), 87,3% (6,98 W, nucleos 9,9%), **93,2% (5,26 W, nucleos 4,2%)**. Nada alem de PC2. **HybridCores descartado** (a parte que roda; o kext segue carregado). Nunca medimos os estados do pacote no Windows nesta maquina: e a referencia que falta para separar maquina/BIOS de macOS.
- **18/12 01h04 e 01h06, tela apagada pelo macOS (`pmset displaysleepnow`; `tools/macos-medir-tela-apagada.sh`, `testes/energia/xegfx-telaoff-*`; BT desligado com o segurador, tomada, Claude fechado).** Medido: no XeGfx "apagar" so zera o brilho (PWM `c8258` 7222 → 0); pipe A (`70008 c0000024`), plano, DDI A e energia do painel (`c7204 67`) continuam ligados. E os nucleos acordam: 27,4% ativos (PC2 67%, 11,3 W) e 87,5% (PC2 2,9%, 13,4 W), contra ~4% com a tela acesa. Algo gira na CPU quando a tela dorme (o 15,6 W de 17/12 com a tela apagada era isso). Leitura com o Claude aberto (usuario mexeu, nao vale): WindowServer 25%, kernel_task 13%. Proximo: repetir com o `top` gravado pelo script (759e109).
- **18/12 01h10, tela apagada de novo com o `top` gravado (`xegfx-telaoff2-*`, Claude fechado):** nucleos 84,7% ativos, PC2 2,5%, 12,8 W. Culpado medido: **`apfsd` a ~80% de CPU nos 75 s** (manutencao do APFS que o macOS so roda com o usuario ocioso/tela apagada: atividade XPC `com.apple.apfsd.splitter_telemetry_report`, ~270 consultas ao OpenDirectory no log); WindowServer 0,9%, kernel_task 4,7%. Nao e o driver. Medir com a tela apagada so depois que essa manutencao terminar; e no XeGfx a tela apagada continua com o pipe ligado (so o brilho zera), entao nao separa a tela do resto.
- **18/12 01h40, causas de saida do pacote em janelas de 1 s (medido, XeGfx, Claude aberto: nucleos 11-17%):** por segundo o pacote entra em C2 ~200-400 vezes e tenta descer ("C2R") ~1100-3500 vezes; **cada tentativa e barrada por `VCODE_BUSY` (contagens quase iguais as do C2R: 3079/3135, 3003/3064, 2772/2826, 3458/3543, 1495/1527, 1085/1105)** = o controlador de energia (pcode) recusa. Depois: `SB_NS` 5-11 mil/s, LATENCY ~150-230/s, NOT_L1 ~0-640/s. Ninguem pede CPU em laco (nucleos dormem, GT 0,1%): quem diz nao e o pcode. Suposicao: o GOP deixa a memoria presa (pontos QGV/SAGV) para a tela dele, e so um driver de tela solta (i915: `icl_pcode_restrict_qgv_points`); o driver da Apple faz isso no WEX, ninguem faz no pendrive (o que tambem explica o modo manual). Teste: bit 6 de `debug.xefb_power` (commit acima), pacote `pacotes/20261218-qgv` (= dbuf + XeGfxIntelFB novo).
- **18/12 01h29-01h33, chave 64 (todos os pontos de memoria liberados no pcode; conferido: DDR5, 4 pontos QGV dclk 120/216/264/288 = ~2000-4800 MT/s, 3 PSF, pedido 000 aceito de primeira, resposta 0)** (`testes/energia/xegfx-qgv64-*`; BT desligado com o segurador, tomada, Claude fechado). Medido: PC2 88,7% (5,95 W), **91,0% (5,27 W)**, 90,1% (5,68 W). Nada alem de PC2. **QGV descartado.** Correcao da nota de 01h40: VCODE_BUSY ~ C2R tambem aparece no dia de PC10 do WEX (`logs/macos/pkgc-pc10-gc6-20261121-2347.txt`: C2R 6515, VCODE_BUSY 8397), entao essa proporcao e normal e nao aponta o culpado.
- 18/12 01h50: bit 7 de `debug.xefb_power` (commit acima, so teste): plano 1 e cursor desligados por 120 s, pipe ligado, volta sozinho. Separa a leitura da memoria pela tela do resto. Pacote `pacotes/20261218-blank` (= qgv + XeGfxIntelFB novo). NAO instalado.
- **18/12 01h43, causas por segundo com a chave 64 (`tools/macos-causas.sh`, `testes/energia/causas-qgv64-014349.txt`; 20 janelas de 1 s, Claude fechado, BT desligado).** Medido: **GPU fora** (RC6 99-100%, GT 0,0%); PC2 91-96%, nucleos 2-5%, 5,0-5,5 W. Por segundo, estavel: C0/C2 ~130, C2R ~260 (VCODE_BUSY igual), **LATENCY ~100 e RING_C7 ~100** (algo periodico a 100 Hz), **SB_NS ~15.000** (contador da volta; ~15 mil/s em todas), PECI ~10, SNOOP ~30, NOT_L1 ~0. Suposicao: SB_NS ~ 120 Hz x 1080 linhas / 8 = leituras de memoria da tela em pedacos pequenos (so o nivel 0 de marca d agua). Proximos: chave 65 (niveis 1-7 + QGV) vendo se o SB_NS cai; e a tela preta (bit 7), onde ele deve sumir.
- **18/12 01h55, CHAVE 65 = niveis de marca d agua 1-7 + todos os pontos de memoria (QGV): PC8!** (`testes/energia/causas-wm65-*`; 20 janelas de 1 s, Claude fechado, BT desligado com o segurador, tomada, RTX cortada, tela acesa e parada, sem PSR). Medido: **PC8 46-60%, PC2 31-34%, PC6 1-6%, PC3 0-7%; pacote 2,5-3,7 W (maioria 2,5-2,7 W)**; nucleos 3-9%, GT 0-1,3%. O `SB_NS` (~15 mil/s) sumiu; entradas em C8 ~1000-1150/s; LATENCY ~110/s; pipe sem falta de dados (`status 60000000`). Referencia do WEX (12/11): PC8 64-66%, 2,0-2,2 W. Antes, a chave 15 (niveis + memory-up + DCPR + DMC, sem QGV) e a 64 (so QGV) davam PC2: **e preciso os dois juntos** (suposicao ate medir a chave 1 sozinha com o QGV de volta ao ponto mais rapido).
- **18/12 01h50-01h52, CHAVE 1 (so os niveis de marca d agua; QGV preso no ponto mais rapido: pedido `307` aceito)** (`testes/energia/causas-wm1-015050` e `-015145`; mesmas condicoes). Medido: **PC8 53-61%, PC2 32-34%, 2,5-3,1 W** — igual a chave 65. **O QGV nao e necessario; corrige a suposicao de 01h55.** O que mudou desde 17/12, quando as chaves 1/7/15 davam PC2 (BT desligado, mas porta do BT 100% ligada): o segurador do IntelBTPatcher (fork, f9a51c4) deixa a porta do BT 97-100% suspensa. **Conclusao: precisa dos dois juntos — niveis de marca d agua 1-7 (XeGfxIntelFB bit 0) e a porta USB do BT dormindo; cada um sozinho da PC2** (medido nos dois sentidos: chave 0 + segurador = PC2 hoje; chave 7 sem segurador = PC2 em 17/12).
- **18/12 01h54-02h01, chave 1 com o BT LIGADO (medido, `testes/energia/xegfx-wm1-*`; tomada, Claude fechado, segurador ligado, filtro em modo 0):** sem aparelho conectado: porta do BT 81-92% suspensa, **PC8 48-54%, 3,0-3,5 W** (o BT ligado custa ~0,5 W). Com o mouse G603 conectado e parado: porta 74-82% LIGADA, **PC8 10-15%, PC2 78-81%, 6,2-7,0 W**. A varredura ja nao segura a porta (AirDrop/Handoff desligados desde ontem); quem segura agora e o trafego do mouse conectado. `accept list 0` no filtro: o macOS nao poe o mouse na lista de aceitos. Proximo: ver que trafego o mouse gera parado e se um ocio menor (`ibtidle`, hoje 2000 ms) basta.
- **18/12 02h10, repouso etapa 1 escrita (diagnostico, generico):** boot-arg `-xefbsleep` faz o XeGfxIntelFB tirar a marca `kIOPMPreventSystemSleep` dos estados que o IONDRVFramebuffer registra (override de `registerPowerDriver`) e, em `setPowerState`, gravar 44 registradores da tela (e 3 da GPU) na descida e na subida, antes de mexer em qualquer coisa: `sysctl debug.xefb_sleep_info` (sem sudo; `*` marca o que mudou), log do kernel ("sleep down/up") e propriedades `XeFBSleepDown/Up`. Na descida apaga o PWM; na subida devolve (reescreve tudo se o PWM foi perdido). Sem o boot-arg nada muda. Pacote `20261218-sono` (XeGfxIntelFB 6F09FD3F; inclui o bit 7). Ainda nao testado.
- **18/12 02h13-07h06, repouso etapa 1, 1a tentativa (medido no log):** com `-xefbsleep` o `.Display_boot` saiu da lista; Repousar as 02:15:13 iniciou o sono de verdade (`sleep reason Software Sleep`, `askChangeDown`, `tellChangeDown`, apps avisados). O WindowServer segurou a resposta ("Display sleep not yet completed, defer ack of IOPM sleep", ate 30 s); as 02:15:36 a tela foi acordada (23 s, antes do fim da espera) e as 02:15:55 veio o desligamento. A tela so foi ao estado 1 (tela apagada): registradores iguais na descida e na subida, como esperado. **Nao chegou a dormir: o teste nao respondeu ainda.** Desligar antes dos 3 min da confirmacao deixou `xegfx-boot-starts`=1, e os dois boots seguintes (07:04, 07:06) recusaram o XeGfx por desenho (`the last native start was never confirmed: declining`): por isso subiu sem Metal. Repetir: esperar o CONFIRMADO, Repousar e nao tocar por 2 min.
