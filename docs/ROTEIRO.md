# Roteiro de investigação — Dell G15 5530 (`8086:a78b`)

Proposta de 16/12/2026. Nada daqui foi executado ainda. Cada etapa tem um critério de saída; as etapas 3 e 4 decidem se o projeto continua.

## 0. Isolar antes de instalar

Não use `package/install.sh` no macOS diário, nem apontando para a EFI de um pendrive: só o `config.plist` fica no pendrive, o resto muda o volume que está rodando.

- **Volume:** um segundo macOS 26.7.3 (25G342) em outro volume APFS. O instalador foi testado só nesse build.
- **EFI:** um pendrive só de teste, separado do pendrive de socorro.
- **Kexts da NullMoth fora desse volume.** O `XeGfxAccel` declara a mesma classe (`NMXAccel`) do `NMXAccel.kext` da NullMoth e casa com a mesma GPU; os dois juntos devem colidir.
- **AMFI:** o `set-config.py` põe `amfi=0x80` e `amfi_get_out_of_my_way=0x1`. Num sistema que usa AMFIAnchor, rever isso antes.
- **Reinício automático:** o LaunchDaemon `com.local.g15-xegfx` restaura e reinicia sozinho se não houver imagem ou se o driver acusar hang nos 3 primeiros minutos.

Pronto quando: o volume de teste inicia pelo pendrive de teste sem o XeGfx, e o diário inicia igual sem o pendrive.

## 1. Compilar daqui (sem reiniciar)

| Fonte | Revisão |
|---|---|
| drm-kmod | `c16de0f` |
| freebsd-src | `d2145e9` |
| Mesa / libdrm | `bffd919` / `b97cbde` |
| SDK | 15.4 (o gupaixao trocou o 15.5) |

- O repositório não traz as fontes nem um script que as baixe: os caminhos `~/src/xe-src` e `~/src/xe-userland` são fixos. Primeiro commit útil: um script de fontes com as revisões fixadas.
- O `tools/link.sh` chama `~/src/kcabi/linkcheck.py`, do [WTLKcAbi](https://github.com/watchthelight-labs/WTLKcAbi): clonar ali também.

Pronto quando: todas as fontes compilam, as checagens de link passam e o kext exporta os mesmos símbolos do pacote do gupaixao.

## 2. Primeiro boot

1. Estágios 1 a 6 à mão (`debug.xegfx_stage=N`), um por vez, guardando `debug.xegfx_log`.
2. Depois o boot nativo (`xegfxboot=1`).

Não rodar `spindump` nem `stackshot`: houve dois panics.

Pronto quando: três boots seguidos chegam à área de trabalho com `CONFIRMADO` no `ativo.log`, sem `GPU HANG`, `wedged` ou `resetting`.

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

## 5. Fluidez: de 37 para 120 fps

Cada quadro é copiado para o framebuffer do firmware. Começar pelo ramo `xe-zerocopy-flip` do WTLIntelGfx (1 commit, 30/10, flip sem cópia atrás de `xezcflip`), usando `debug.xegfx_eb` para medir antes e depois.

## 6. Depois

- **RTX junto:** tirar `-nvoff` e ver se o driver da NVIDIA e o XeGfx convivem (dois aceleradores, dois plugins Metal). Sem isso não há HDMI.
- **Repouso:** nada foi testado. Suspeito nº 1: o GuC perde o firmware no Deep Idle e precisa ser recarregado.
- **Vídeo por hardware:** não existe em nenhuma camada; a Mesa é compilada sem codecs. É o item mais caro e o que mais pesa no uso diário.
- **Panic do `spindump`:** uma CPU não responde ao NMI. O WTLIntelGfx tem um panic parecido em aberto (CPU com interrupções desligadas).

## Acompanhar no WTLIntelGfx

A base é a ponta do `main` deles em 30/11 (`137618a`). Fora dela há três ramos: `xe-next` (2 commits), `xe-zerocopy-flip` (1) e `intel-brightness` (1; aqui o brilho já foi resolvido de outro jeito).
