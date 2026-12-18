#!/usr/bin/env python3
"""config.plist do pendrive do XeGfx a partir do config do dia a dia (que so e lido).
config-pendrive.py preparar|manual|nativo|arg|sem-arg|rtx-corta|rtx-normal|nvidia|sem-nvidia|ver <entrada> <saida> [boot-arg]"""
import os, plistlib, sys
modo, ent, sai = sys.argv[1:4]
extra = sys.argv[4] if len(sys.argv) > 4 else ''
G = '7C436110-AB2A-4BBB-A880-FE41995C9F82'; IG = 'PciRoot(0x0)/Pci(0x2,0x0)'; LPC = 'PciRoot(0x0)/Pci(0x1F,0x0)'
with open(ent, 'rb') as f: d = plistlib.load(f)
nv = d['NVRAM']['Add'][G]; dp = d.setdefault('DeviceProperties', {}).setdefault('Add', {})
ba = nv.get('boot-args', '').split()
nome = lambda x: x.split('=')[0]
pronto = '-g15xegfx' in ba
if modo != 'preparar' and not pronto:
    sys.exit('este config nao e o do pendrive do XeGfx')
if modo == 'preparar':
    if pronto: sys.exit('a EFI do disco esta com o config do XeGfx? pare e confira')
    # sem isto o boot normal herdaria pela NVRAM os boot-args do pendrive
    if 'boot-args' not in d['NVRAM'].get('Delete', {}).get(G, []):
        sys.exit('a EFI do disco nao lista boot-args em NVRAM/Delete: o boot normal herdaria os do pendrive. Parei.')
    for k in d['Kernel']['Add']:
        if k['BundlePath'].startswith(('WhateverXe', 'WhateverGreen', 'XeGuC', 'NootedBlue')) and k.get('Enabled'):
            k['Enabled'] = False; print('desligado:', k['BundlePath'])
    for b in d['Kernel'].get('Block', []):
        if b.get('Identifier') == 'com.apple.iokit.IONDRVSupport' and b.get('Enabled'):
            b['Enabled'] = False; print('liberado: IONDRVSupport')
    # nenhum driver da Apple casa com ffff; os do XeGfx so casam com ele e leem o ID real (A78B) no espaco PCI
    dp[IG] = {'device-id': b'\xff\xff\x00\x00'}
    dp.setdefault(LPC, {})['g15-origem'] = 'pendrive-xegfx'
    d['Misc']['Boot']['LauncherOption'] = 'Disabled'
    fora = ('wex', '-wex', 'xeguc', '-xeguc', 'igfx', '-igfx', 'nvfb', 'nvaccel', 'nvrm', 'nvreg', '-nvoff', '-g15egpu', '-g15fan-rtxpm', '-allow3d')
    ba = [x for x in ba if not x.startswith(fora)] + ['-nvoff', 'nvfb=0', 'nvaccel=0', '-g15xegfx']
elif modo == 'manual': ba = [x for x in ba if nome(x) != 'xegfxboot']
elif modo == 'nativo': ba = [x for x in ba if nome(x) != 'xegfxboot'] + ['xegfxboot=1']
elif modo in ('arg', 'sem-arg'):
    if not extra or ' ' in extra or nome(extra) in ('-g15xegfx', 'xegfxboot'): sys.exit('diga um boot-arg')
    ba = [x for x in ba if nome(x) != nome(extra)] + ([extra] if modo == 'arg' else [])
elif modo in ('nvidia', 'sem-nvidia'):
    # nvidia: a RTX volta a ser uma segunda GPU Metal (NullMoth, fork G15 com GC6) e a Intel continua compondo a tela,
    # como no Windows e nos MacBook Pro: RTX com energia desde o boot e os boot-args da NVIDIA da EFI diaria (09/12).
    # O AAPL,iokit-ignore-ndrv na RTX fica: o NVRMFB nao passa pelo IONDRV. sem-nvidia volta ao -nvoff (a RTX segue com
    # energia ate um rtx-corta).
    NV = ['nvfb=1', 'nvaccel=1', '-g15fan-rtxpm-corte', 'nvfbheads=4', '-g15fbsrwc', 'nvrmnvpcf=1',
          'nvregdwords=DynamicPowerManagement=3;DynamicPowerManagementVideoMemoryThreshold=0;PCIEPowerControl_8086a7190bf81028=39',
          'nvrmdynpm=2']
    # -s0ixemptyrpd3 sai com a NVIDIA: em GC6 o link da RTX cai e a porta iria a D3hot por baixo do RM
    fora = {'-nvoff', 'nvfb', 'nvaccel', '-g15fan-rtxpm-corte', 'nvfbheads', 'nvrmnvpcf', 'nvregdwords', 'nvrmdynpm', '-g15fbsrwc'}
    if modo == 'nvidia': fora.add('-s0ixemptyrpd3')
    ba = [x for x in ba if nome(x) not in fora] + (NV if modo == 'nvidia' else ['-nvoff', 'nvfb=0', 'nvaccel=0'])
    if modo == 'nvidia':
        tab = d['ACPI']['Add']; tab[:] = [a for a in tab if a['Path'] != 'SSDT-RTXBOOT.aml']
        for fn in ('0x0', '0x1'):
            k = 'PciRoot(0x0)/Pci(0x1,0x0)/Pci(0x0,%s)' % fn
            if dp.get(k, {}).get('class-code') == b'\xff\xff\xff\xff':
                del dp[k]['class-code']
                if not dp[k]: del dp[k]
elif modo in ('rtx-corta', 'rtx-normal'):
    # RTX sem energia desde o boot e fora da vista do macOS, como no modo so-UHD de outubro: o G15Fan ve o GBOF deste SSDT e
    # chama o GOFF do SSDT-RTXKEXT. So neste pendrive; ela volta sozinha no proximo boot sem isto
    tab = d['ACPI']['Add']; corta = modo == 'rtx-corta'
    if corta and not any(a['Path'] == 'SSDT-RTXKEXT.aml' and a.get('Enabled') for a in tab): sys.exit('falta o SSDT-RTXKEXT: nao ha como cortar')
    if corta and not any(k['BundlePath'] == 'G15Fan.kext' and k.get('Enabled') for k in d['Kernel']['Add']): sys.exit('falta o G15Fan: nao ha como cortar')
    tab[:] = [a for a in tab if a['Path'] != 'SSDT-RTXBOOT.aml']
    if corta: tab.append({'Comment': 'RTX sem energia desde o boot', 'Enabled': True, 'Path': 'SSDT-RTXBOOT.aml'})
    for fn in ('0x0', '0x1'):
        k = 'PciRoot(0x0)/Pci(0x1,0x0)/Pci(0x0,%s)' % fn
        if corta: dp.setdefault(k, {})['class-code'] = b'\xff\xff\xff\xff'
        elif dp.get(k, {}).get('class-code') == b'\xff\xff\xff\xff':
            del dp[k]['class-code']
            if not dp[k]: del dp[k]
# o IONDRV generico (liberado acima para a UHD) se ligava a RTX sem driver (nvfb=0): um framebuffer morto que o
# WindowServer nunca abre segura o aviso de sono do IOGraphics a todos (sem tela de bloqueio, 30 s no sono)
if modo != 'ver': dp.setdefault('PciRoot(0x0)/Pci(0x1,0x0)/Pci(0x0,0x0)', {})['AAPL,iokit-ignore-ndrv'] = b'\x01\x00\x00\x00'
print('RTX sem IONDRV:', 'AAPL,iokit-ignore-ndrv' in dp.get('PciRoot(0x0)/Pci(0x1,0x0)/Pci(0x0,0x0)', {}))
print('NVIDIA:', 'NullMoth ligado' if 'nvaccel=1' in ba else 'desligada (-nvoff)')
print('RTX:', 'sem energia' if any(a['Path'] == 'SSDT-RTXBOOT.aml' and a.get('Enabled') for a in d['ACPI']['Add']) else 'normal')
print('modo:', 'nativo' if 'xegfxboot=1' in ba else 'manual'); print('boot-args:', ' '.join(ba)); print('UHD:', dp.get(IG))
if modo != 'ver':
    nv['boot-args'] = ' '.join(ba); t = sai + '.novo'
    with open(t, 'wb') as f: plistlib.dump(d, f, sort_keys=False)
    os.replace(t, sai)
