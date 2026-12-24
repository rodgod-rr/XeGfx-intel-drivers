import Foundation

/// Apple's names for the models an OpenCore EFI usually imitates.
private let modelNames = [
    "MacBookPro16,1": "MacBook Pro (16-inch, 2019)", "MacBookPro16,4": "MacBook Pro (16-inch, 2019)", "MacBookPro16,2": "MacBook Pro (13-inch, 2020, four ports)",
    "MacBookPro16,3": "MacBook Pro (13-inch, 2020, two ports)", "MacBookPro15,1": "MacBook Pro (15-inch, 2018/2019)", "MacBookPro15,3": "MacBook Pro (15-inch, 2019)",
    "MacBookPro15,2": "MacBook Pro (13-inch, 2018/2019)", "MacBookPro15,4": "MacBook Pro (13-inch, 2019)", "MacBookAir9,1": "MacBook Air (2020)", "MacBookAir8,1": "MacBook Air (2018)",
    "iMac19,1": "iMac (27-inch, 2019)", "iMac19,2": "iMac (21.5-inch, 2019)", "iMac20,1": "iMac (27-inch, 2020)", "iMac20,2": "iMac (27-inch, 2020)",
    "iMacPro1,1": "iMac Pro (2017)", "MacPro7,1": "Mac Pro (2019)", "Macmini8,1": "Mac mini (2018)"]
func modelName(_ id: String) -> String {
    if let n = modelNames[id] { return n }
    return [("MacBookPro", "MacBook Pro"), ("MacBookAir", "MacBook Air"), ("MacBook", "MacBook"), ("iMacPro", "iMac Pro"), ("iMac", "iMac"), ("MacPro", "Mac Pro"), ("Macmini", "Mac mini")]
        .first { id.hasPrefix($0.0) }?.1 ?? id }

/// What a boot argument does, for the ones people meet most.
private let argTexts: [(String, Loc)] = [
    ("-xegfxteste", Loc("Marca a EFI de teste do XeGfx", "Marks the XeGfx test EFI")), ("xegfxboot=", Loc("O XeGfx liga a GPU no boot", "XeGfx starts the GPU at boot")),
    ("xegfxdual=", Loc("Modo de duas GPUs do XeGfx", "XeGfx dual GPU mode")), ("xegfxmux=", Loc("Painel que troca de GPU (em construção)", "Panel that changes GPU (being built)")), ("xegfxboost=", Loc("Relógio da GPU alto nas animações", "GPU clock kept up during animations")), ("-xegfxnoflip", Loc("Copia cada quadro para o painel", "Copies each frame to the panel")),
    ("-xegfxnovp9", Loc("Sem VP9 por hardware", "No hardware VP9")), ("-xeintelfboff", Loc("Painel no vídeo básico da Apple", "Panel on Apple's basic framebuffer")),
    ("xeintelfbpower=", Loc("Economia de energia da tela", "Screen power settings")), ("-xefbsleep", Loc("Registra o repouso da tela", "Logs display sleep")),
    ("hcmode=", Loc("Modo dos núcleos P e E", "P and E core mode")), ("hcpower=", Loc("Modo dos núcleos na bateria e na tomada", "Core mode on battery and on AC")),
    ("-hclpe", Loc("Núcleos LP-E (Panther Lake) à parte dos E", "LP-E cores (Panther Lake) apart from the E ones")),
    ("hcpl1=", Loc("Limite de energia do processador, em watts", "CPU power limit, in watts")), ("ctrsmt=", Loc("Modo do CpuTopologyRebuild", "CpuTopologyRebuild mode")),
    ("-nvoff", Loc("Driver da NVIDIA desligado", "NVIDIA driver off")), ("nvfb=", Loc("Tela pelo driver da NVIDIA", "Display through the NVIDIA driver")),
    ("nvaccel=", Loc("Aceleração do driver da NVIDIA", "NVIDIA driver acceleration")), ("amfi", Loc("Conferência de assinaturas do macOS (AMFI)", "macOS signature checks (AMFI)")),
    ("-v", Loc("Mostra o texto do boot", "Shows the boot text")), ("keepsyms=", Loc("Nomes nos relatórios de pânico", "Names in panic reports")), ("debug=", Loc("Depuração do kernel", "Kernel debugging")),
    ("msgbuf=", Loc("Tamanho do log do kernel", "Kernel log size")), ("alcid=", Loc("Layout do áudio", "Audio layout")), ("npci=", Loc("Ajuste do PCI", "PCI workaround")),
    ("revpatch=", Loc("Opções do RestrictEvents", "RestrictEvents options")), ("-wegnoegpu", Loc("Desliga a GPU dedicada (WhateverGreen)", "Turns the discrete GPU off (WhateverGreen)")),
    ("ipc_control_port_options=", Loc("Permissões entre processos", "Permissions between processes"))]
func argText(_ a: String) -> Loc? {
    if let b = bootOptions.first(where: { $0.id == a }) { return b.text }
    return argTexts.first { $0.0.hasSuffix("=") || $0.0 == "amfi" ? a.hasPrefix($0.0) : a == $0.0 }?.1 }
func currentArgs() -> [String] { (sys("kern.bootargs") ?? "").split(separator: " ").map(String.init) }

/// P, E or LP (low power, from 0.5.2 on) for each CPU, as IntelHybridCores tells it; empty without it or on a CPU with one kind only.
func coreKinds(_ stat: String?) -> (Int) -> String {
    func mask(_ n: String) -> UInt64 { guard let s = stat, let r = s.range(of: " \(n) 0x[0-9a-f]+", options: .regularExpression) else { return 0 }
        return UInt64(s[r].dropFirst(n.count + 4), radix: 16) ?? 0 }
    let e = mask("E"), l = mask("LPE")
    return { i in e | l == 0 || i > 63 ? "" : l >> UInt64(i) & 1 == 1 ? "LP" : e >> UInt64(i) & 1 == 1 ? "E" : "P" }
}
