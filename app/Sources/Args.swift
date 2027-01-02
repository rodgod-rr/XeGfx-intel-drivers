import Foundation

/// The boot arguments of the drivers this app deals with, in words and by use: XeGfx, IntelHybridCores and the NVIDIA kexts that come with XeGfx.
/// Only what has run on a real machine is here. The names are checked against the drivers by tests/main.swift and tools/tests/test_app_args.sh.
enum ArgUse: CaseIterable { case sleep, speed, display, display12, display13, cores, nvidia, beta, trouble
    var title: Loc { switch self {
        case .sleep: Loc("Sono", "Sleep"); case .speed: Loc("Desempenho", "Performance"); case .display: Loc("Tela", "Display"); case .display12: Loc("Display 12", "Display 12")
        case .display13: Loc("Display 13", "Display 13"); case .cores: Loc("Núcleos P e E", "P and E cores"); case .nvidia: Loc("NVIDIA", "NVIDIA"); case .beta: Loc("Beta", "Beta"); case .trouble: Loc("Diagnóstico", "Diagnosis") } }
    var about: Loc { switch self {
        case .sleep: Loc("O que acontece quando o Mac dorme.", "What happens when the Mac sleeps."); case .speed: Loc("Animações e memória da GPU Intel.", "Animations and memory of the Intel GPU.")
        case .display: Loc("Brilho, cores e resoluções, em qualquer GPU Intel aceita.", "Brightness, colours and resolutions, on any accepted Intel GPU.")
        case .display12: Loc("Só para Tiger Lake, Rocket Lake, Alder Lake-S e Raptor Lake-S/HX.", "Only for Tiger Lake, Rocket Lake, Alder Lake-S and Raptor Lake-S/HX.")
        case .display13: Loc("Só para Alder Lake-P/U/H/N e Raptor Lake-P/U/H.", "Only for Alder Lake-P/U/H/N and Raptor Lake-P/U/H.")
        case .cores: Loc("Opções do IntelHybridCores. O padrão já serve para a maioria.", "Options of IntelHybridCores. The defaults suit most people."); case .nvidia: Loc("Para quem tem também uma GPU NVIDIA.", "For who also has an NVIDIA GPU.")
        case .beta: Loc("Testados em poucas máquinas: experimente antes por um pendrive. Aparecem também na categoria de cada um.", "Tested on few machines: try them from a USB stick first. They are in their own category too.")
        case .trouble: Loc("Desligam uma parte, para achar a causa de um problema. Não deixe ligados sem precisar.", "Each turns a part off, to find what causes a problem. Do not leave them on without need.") } }
}
enum ArgDriver { case xegfx, cores, nvidia }
struct ArgPick { var value: String, text: Loc }
/// A value the person types: what it looks like, and the pattern it has to match.
struct ArgTyped { var hint: Loc, pattern: String }
struct ArgInfo: Identifiable {
    var id: String, use: ArgUse, driver = ArgDriver.xegfx
    var args: [String]                       // all of them together; with picks or typed, one name ending in "="
    var title: Loc, what: Loc, beta = false, care: Loc? = nil, picks: [ArgPick] = [], typed: ArgTyped? = nil
    var name: String? { picks.isEmpty && typed == nil ? nil : args[0] }
}

let argList12 = "249881", argInfos: [ArgInfo] = [
    // sleep
    ArgInfo(id: "sleep", use: .sleep, args: ["-xefbsleep"], title: Loc("Permitir que o Mac durma", "Allow the Mac to sleep"),
        what: Loc("Sem ele, o driver da tela proíbe o sono. Também registra no log cada passo do sono.", "Without it the display driver forbids sleep. It also logs each step of a sleep."),
        care: Loc("O notebook precisa saber dormir: no nosso, quem cuida disso é o S0ixStandby (Deep Idle). O sono S3 voltou com imagem num notebook só, e ainda está em teste.", "The laptop itself must be able to sleep: on ours S0ixStandby does that (Deep Idle). S3 sleep came back with a picture on one laptop only, and is still being tested.")),
    ArgInfo(id: "pm", use: .sleep, args: ["xegfxpm="], title: Loc("GPU Intel durante o sono", "Intel GPU during sleep"),
        what: Loc("O normal é o driver desligar a GPU antes do sono e ligá-la na volta. Sem isso, em alguns notebooks a GPU não volta.", "Normally the driver takes the GPU down before a sleep and brings it up after it. Without that, the GPU does not come back on some laptops."),
        picks: [ArgPick(value: "2", text: Loc("Também em D3: funciona, sem ganho conhecido", "In D3 too: works, no known gain")), ArgPick(value: "0", text: Loc("Não desligar, como até a 0.3.0", "Leave it up, as until 0.3.0"))]),
    // performance
    ArgInfo(id: "boost", use: .speed, args: ["xegfxboost="], title: Loc("Relógio da GPU nas animações", "GPU clock in animations"),
        what: Loc("O normal é subir o relógio mínimo da GPU enquanto as janelas estão atrasadas e devolvê-lo 0,2 s depois. Com vídeo na tomada gastou no máximo 0,1 W a mais; na bateria não foi medido.",
                  "Normally the GPU's lowest clock goes up while windows are late and back 0.2 s later. With video on AC it took 0.1 W more at most; not measured on battery."),
        picks: [ArgPick(value: "0", text: Loc("Não subir, como até a 0.3.0", "Do not raise it, as until 0.3.0")), ArgPick(value: "1", text: Loc("Subir: já é o normal", "Raise it: already the normal"))]),
    // display
    ArgInfo(id: "aux", use: .display, args: ["xeintelfbaux=1"], title: Loc("Brilho em tela OLED", "Brightness on an OLED panel"),
        what: Loc("Para painéis que recebem o brilho pelo cabo da tela, como a maioria dos OLED. Ligue se a barra de brilho não faz nada.", "For panels that take the brightness over the display cable, as most OLED ones do. Turn it on if the brightness slider does nothing."), beta: true,
        care: Loc("Visto funcionando em dois notebooks.", "Seen working on two laptops.")),
    ArgInfo(id: "blmin", use: .display, args: ["xeintelfbblmin="], title: Loc("Brilho mínimo", "Lowest brightness"),
        what: Loc("O menor brilho que a barra alcança, de 0 a 64 em 255. O normal é 13, ou o que o firmware indicar.", "The lowest level the slider reaches, 0 to 64 out of 255. Normally 13, or what the firmware gives."),
        care: Loc("Com 0 a tela pode apagar no mínimo.", "With 0 the screen may go dark at the lowest step."), typed: ArgTyped(hint: Loc("0 a 64", "0 to 64"), pattern: "([0-9]|[1-5][0-9]|6[0-4])")),
    ArgInfo(id: "pipemisc", use: .display, args: ["xeintelfbpipemisc=1"], title: Loc("Degradês sem faixas", "Gradients without bands"),
        what: Loc("Arredonda as cores como o Linux. Para painéis de 6 bits que mostram faixas em degradês.", "Rounds colours as Linux does. For 6-bit panels that show bands in gradients."), beta: true),
    ArgInfo(id: "fbcapex", use: .display, args: ["xegfxagdc_fbcapex=0"], title: Loc("Cores de volta para a GPU", "Colours back on the GPU"),
        what: Loc("Perfil de cor, Night Shift e gama passam a ser feitos pela GPU, e não pela tela. Tente se as cores parecem erradas. Gasta um pouco mais.", "Colour profile, Night Shift and gamma are done by the GPU instead of the display engine. Try it if colours look wrong. It takes a little more power.")),
    ArgInfo(id: "nomodes", use: .display, args: ["-xeintelfbnomodes"], title: Loc("Só a resolução do firmware", "Only the firmware's resolution"),
        what: Loc("Tira as outras resoluções e taxas da lista. Para tela que fica preta ao trocar de resolução.", "Takes the other resolutions and refresh rates off the list. For a screen that goes black on a change of resolution.")),
    // display 12
    ArgInfo(id: "power12", use: .display12, args: ["xeintelfbpower="], title: Loc("Economia de energia da tela", "Screen power saving"),
        what: Loc("Com a imagem parada, a tela se atualiza sozinha e o chip descansa. No sono, o painel desliga por inteiro.", "With a still picture the panel refreshes itself and the chip rests. In sleep the panel goes fully off."), beta: true,
        care: Loc("Em uso diário num Dell G15 5530, e só nele. Em outro notebook a tela pode piscar ou não voltar do sono.", "In daily use on a Dell G15 5530, and only there. On another laptop the screen may flicker or not come back from sleep."),
        picks: [ArgPick(value: argList12, text: Loc("Tudo, como no Dell G15", "All of it, as on the Dell G15"))]),
    ArgInfo(id: "hidpi", use: .display12, args: ["xeintelfbhidpi=1"], title: Loc("Resoluções HiDPI maiores que o painel", "HiDPI resolutions larger than the panel"),
        what: Loc("Até cinco tamanhos a mais nos Ajustes, reduzidos para o painel: letras mais nítidas. Só na tela do notebook. Reserva cerca de 32 MB.", "Up to five more sizes in Settings, shrunk to the panel: sharper text. Built-in panel only. Reserves about 32 MB."), beta: true,
        care: Loc("Pesa mais para a GPU. Junto com \"Menos trabalho nas resoluções reduzidas\", pesa menos.", "Heavier for the GPU. Together with \"Less work in scaled resolutions\" it is lighter.")),
    // display 13
    ArgInfo(id: "power13", use: .display13, args: ["xeintelfbpower="], title: Loc("Tela desligada durante o sono", "Screen off during sleep"),
        what: Loc("Sem ele, no sono só a luz da tela apaga e o painel continua ligado.", "Without it only the backlight goes out in sleep and the panel stays on."), beta: true,
        care: Loc("Só onde o sono já funciona. O mais fundo (DC9) funcionou em dois notebooks: Latitude 7430 e ROG Zephyrus M16.", "Only where sleep already works. The deeper one (DC9) worked on two laptops: Latitude 7430 and ROG Zephyrus M16."),
        picks: [ArgPick(value: "98304", text: Loc("Desliga o painel", "Panel off")), ArgPick(value: "229376", text: Loc("Painel e tela no DC9, mais fundo", "Panel off and display in DC9, deeper"))]),
    ArgInfo(id: "scalerfix", use: .display13, args: ["xeintelfbscalerfix=0"], title: Loc("Sem os ajustes das resoluções reduzidas", "Without the scaled resolutions' settings"),
        what: Loc("O driver acerta três registros quando a resolução não é a do painel, para as linhas não escorregarem. Tente sem eles só se a imagem ficar torta nessas resoluções.", "The driver sets three registers when the resolution is not the panel's own, so that lines do not slip. Try without them only if the picture is skewed there.")),
    // P and E cores
    ArgInfo(id: "hcmode", use: .cores, driver: .cores, args: ["hcmode="], title: Loc("Modo dos núcleos", "Core mode"),
        what: Loc("Onde rodam as tarefas de fundo. O normal é o 2: fundo nos núcleos E, o resto nos P. Áudio e vídeo nunca são mexidos.", "Where background work runs. The default is 2: background on E-cores, the rest on P-cores. Audio and video are never touched."),
        picks: [ArgPick(value: "4", text: Loc("4: fundo só nos E. Menos calor, fundo mais lento", "4: background only on E. Cooler, slower background")), ArgPick(value: "3", text: Loc("3: também downloads e exportações nos E", "3: downloads and exports on E too")),
                ArgPick(value: "1", text: Loc("1: só o fundo prefere os E", "1: only background prefers E")), ArgPick(value: "0", text: Loc("0: desligado", "0: off"))]),
    ArgInfo(id: "hcpower", use: .cores, driver: .cores, args: ["hcpower="], title: Loc("Modo na bateria e na tomada", "Mode on battery and on AC"),
        what: Loc("Troca o modo sozinho quando você liga ou tira o carregador. Manda mais que o modo fixo.", "Changes the mode by itself when the charger goes in or out. It wins over the fixed mode."),
        picks: [ArgPick(value: "4,2", text: Loc("Bateria: 4, econômico. Tomada: 2, normal", "Battery: 4, saving. AC: 2, normal")), ArgPick(value: "3,2", text: Loc("Bateria: 3. Tomada: 2, normal", "Battery: 3. AC: 2, normal"))]),
    ArgInfo(id: "hcpl1", use: .cores, driver: .cores, args: ["hcpl1="], title: Loc("Limite de energia do processador", "CPU power limit"),
        what: Loc("Watts que o processador pode manter: bateria, tomada. Muitas BIOS o prendem no valor mínimo, que no Windows o programa do fabricante sobe. 0 deixa o da BIOS.",
                  "Watts the CPU may keep up: battery, AC. Many firmwares hold it at the lowest value, which the maker's program raises on Windows. 0 leaves the firmware's."),
        care: Loc("Mais desempenho é mais calor. Use o valor que o seu notebook usa no Windows (o HWiNFO mostra). O nosso i5-13450HX usa 55,157.", "More performance is more heat. Use the value your laptop has on Windows (HWiNFO shows it). Our i5-13450HX uses 55,157."),
        typed: ArgTyped(hint: Loc("bateria,tomada: 55,157", "battery,AC: 55,157"), pattern: "([0-9]{1,3}|msr),([0-9]{1,3}|msr)")),
    ArgInfo(id: "hctput", use: .cores, driver: .cores, args: ["-hctput"], title: Loc("Prioridade para trabalho pesado", "Priority to heavy work"),
        what: Loc("Usa os núcleos E antes do HyperThreading dos P. Para compilar e renderizar.", "Uses the E-cores before the P-cores' HyperThreading. For compiling and rendering.")),
    ArgInfo(id: "hclpe", use: .cores, driver: .cores, args: ["-hclpe"], title: Loc("Núcleos LP-E à parte", "LP-E cores apart"),
        what: Loc("Só para Panther Lake: mostra os núcleos LP-E como um terceiro tipo.", "Only for Panther Lake: shows the LP-E cores as a third kind."), beta: true),
    // NVIDIA
    ArgInfo(id: "gc6", use: .nvidia, driver: .nvidia, args: ["nvrmgc6="], title: Loc("NVIDIA dorme quando ninguém a usa (GC6)", "NVIDIA GPU sleeps when unused (GC6)"),
        what: Loc("A placa dorme e, se o notebook permitir, desliga. Acorda sozinha quando um app precisa. A aba Mux Switch mostra o estado.", "The GPU sleeps and, if the laptop allows it, powers off. It wakes by itself when an app needs it. The Mux Switch tab shows the state."), beta: true,
        care: Loc("Precisa das duas kexts do NullMoth que vêm com o XeGfx (aba Mux Switch). Testado em dois notebooks.", "Needs the two NullMoth kexts that come with XeGfx (Mux Switch tab). Tested on two laptops."),
        picks: [ArgPick(value: "1", text: Loc("Dorme e desliga", "Sleeps and powers off")), ArgPick(value: "2", text: Loc("Só dorme, sem cortar a energia", "Only sleeps, power never cut"))]),
    ArgInfo(id: "mux", use: .nvidia, driver: .nvidia, args: muxArgs, title: Loc("Tela do notebook na NVIDIA (mux)", "Built-in display on the NVIDIA GPU (mux)"),
        what: Loc("Libera o botão da aba Mux Switch, que passa a tela para a NVIDIA e a traz de volta sem reiniciar. São quatro argumentos juntos.", "Enables the button of the Mux Switch tab, which moves the display to the NVIDIA GPU and back without a restart. Four arguments together."), beta: true,
        care: Loc("O nvrmacpibl=1 impede alguns notebooks de iniciar: teste antes pelo pendrive. Precisa das kexts da aba Mux Switch.", "nvrmacpibl=1 stops some laptops from starting: try it from a USB stick first. Needs the kexts of the Mux Switch tab.")),
    ArgInfo(id: "dual", use: .nvidia, args: ["xegfxdual="], title: Loc("Modo de duas GPUs", "Dual GPU mode"),
        what: Loc("O normal é automático: liga quando outra GPU tem driver Metal.", "Normally automatic: on when another GPU has a Metal driver."),
        picks: [ArgPick(value: "0", text: Loc("Sempre desligado", "Always off")), ArgPick(value: "1", text: Loc("Sempre ligado", "Always on"))]),
    ArgInfo(id: "nvoff", use: .nvidia, driver: .nvidia, args: ["-nvoff"], title: Loc("Driver da NVIDIA desligado", "NVIDIA driver off"),
        what: Loc("A placa fica sem driver nesta partida. Bom para o primeiro teste do XeGfx.", "The GPU has no driver in this start. Good for the first test of XeGfx.")),
    // diagnosis
    ArgInfo(id: "novideo", use: .trouble, args: ["xegfxvideo=0"], title: Loc("Sem vídeo por hardware", "No hardware video"),
        what: Loc("Os vídeos passam a ser feitos pelo processador. Tente se um vídeo trava ou fica com defeito.", "Video is done by the CPU. Try it if a video freezes or looks wrong.")),
    ArgInfo(id: "novp9", use: .trouble, args: ["-xegfxnovp9"], title: Loc("Sem VP9 por hardware", "No hardware VP9"), what: Loc("O mesmo, só para VP9, o formato mais comum do YouTube.", "The same, only for VP9, YouTube's most common format.")),
    ArgInfo(id: "noflip", use: .trouble, args: ["-xegfxnoflip"], title: Loc("Copiar cada quadro para a tela", "Copy each frame to the screen"), what: Loc("Tente se a imagem pisca ou aparece cortada. Gasta mais.", "Try it if the picture flickers or tears. It takes more power.")),
    ArgInfo(id: "noscaled", use: .trouble, args: ["xegfxagdc_scaled=0"], title: Loc("Cópia extra nas resoluções reduzidas", "Extra copy in scaled resolutions"),
        what: Loc("Tente se a imagem só aparece errada fora da resolução do painel. O macOS volta a copiar a tela inteira mais uma vez por quadro, como até a 0.3.0. Gasta mais.",
                  "Try it if the picture is wrong only at resolutions other than the panel's own. macOS copies the whole screen once more per frame again, as until 0.3.0. It takes more power.")),
    ArgInfo(id: "nochunk", use: .trouble, args: ["-xegfxnochunk"], title: Loc("Sem reserva de memória", "No memory reserve"), what: Loc("A GPU pede a memória página por página. Mais lento; separa defeito de memória de defeito de desenho.", "The GPU asks for memory page by page. Slower; tells a memory fault from a drawing one.")),
    ArgInfo(id: "vmloose", use: .trouble, args: ["-xegfxvmloose"], title: Loc("Memória em páginas espalhadas", "Memory in scattered pages"),
        what: Loc("A GPU deixa de pedir pedaços contínuos de memória. Para Macs com mais de 48 GB, onde a reserva fica desligada e as janelas são mais lentas.",
                  "The GPU no longer asks for contiguous pieces of memory. For Macs with more than 48 GB, where the reserve is off and windows are slower."), beta: true,
        care: Loc("Em uso num Dell G15 com 16 GB; com 64 GB ainda está em teste.", "In use on a Dell G15 with 16 GB; still being tested with 64 GB.")),
    ArgInfo(id: "airplay", use: .display, args: ["-xegfxairplay"], title: Loc("AirPlay com vídeo por hardware", "AirPlay with hardware video"),
        what: Loc("O espelhamento pelo AirPlay usa o codificador da GPU Intel, em vez do processador.", "AirPlay mirroring uses the Intel GPU's encoder instead of the CPU."), beta: true),
    ArgInfo(id: "flippause", use: .trouble, args: ["xegfxflippause=0"], title: Loc("Espera da tela como antes", "Screen wait as before"),
        what: Loc("Abaixo de 120 Hz o driver voltou a dormir entre os quadros. Isto desfaz: tente se a animação engasga em 60 Hz.", "Below 120 Hz the driver sleeps between frames again. This undoes it: try it if animations stutter at 60 Hz.")),
    ArgInfo(id: "nobl", use: .trouble, args: ["-xeintelfbnobl"], title: Loc("Sem controle de brilho", "No brightness control"), what: Loc("O brilho fica no valor do firmware. Tente se a tela apaga ao mudar o brilho.", "The brightness stays as the firmware left it. Try it if the screen goes dark when it changes.")),
    ArgInfo(id: "fboff", use: .trouble, args: ["-xeintelfboff"], title: Loc("Tela no vídeo básico da Apple", "Display on Apple's basic video"), what: Loc("Desliga só o nosso driver da tela: sem brilho, sem troca de resolução e sem aceleração na tela.", "Turns only our display driver off: no brightness, no change of resolution and no acceleration on screen.")),
    ArgInfo(id: "xeoff", use: .trouble, args: ["-xegfxoff"], title: Loc("XeGfx desligado", "XeGfx off"), what: Loc("O driver da GPU Intel não liga. Para iniciar o Mac quando ele é a causa.", "The Intel GPU driver does not start. To start the Mac when it is the cause.")),
    ArgInfo(id: "hcoff", use: .trouble, driver: .cores, args: ["-hcoff"], title: Loc("IntelHybridCores desligado", "IntelHybridCores off"), what: Loc("O kext carrega e não faz nada.", "The kext loads and does nothing.")),
    ArgInfo(id: "hcschedoff", use: .trouble, driver: .cores, args: ["-hcschedoff"], title: Loc("Sem escolha de núcleos", "No choice of cores"), what: Loc("Mostra os tipos P e E, mas deixa o macOS escolher onde roda cada tarefa.", "Shows the P and E kinds, but macOS chooses where each task runs.")),
    ArgInfo(id: "hcperfoff", use: .trouble, driver: .cores, args: ["-hcperfoff"], title: Loc("Sem os tipos P e E no sistema", "No P and E kinds in the system"), what: Loc("O contrário: escolhe os núcleos, mas não mostra os tipos ao macOS.", "The other way: chooses the cores, but does not show the kinds to macOS.")),
]

// MARK: this Mac

/// The version of the display engine, by the GPU family: what the driver itself goes by.
func displayVersion(_ family: String) -> Int? {
    if ["Tiger Lake", "Rocket Lake", "Alder Lake-S", "Raptor Lake-S"].contains(family) { return 12 }
    if ["Alder Lake-P", "Alder Lake-N", "Raptor Lake-P", "Raptor Lake-U"].contains(family) { return 13 }
    return ["Meteor Lake", "Arrow Lake"].contains(family) ? 14 : nil }
/// Why an option is of no use on this Mac; nil: it is.
func argUnfit(_ i: ArgInfo, _ m: Machine) -> Loc? {
    if i.use == .nvidia, !m.gpus.contains(where: { $0.vendor == "10de" }) { return Loc("não há GPU NVIDIA neste Mac", "this Mac has no NVIDIA GPU") }
    switch i.driver {
    case .nvidia: return nil
    case .cores: return !m.cpu.hybrid ? Loc("este processador não tem núcleos P e E", "this CPU has no P and E cores") : coresFit(m) ? nil : Loc("o IntelHybridCores só funciona no macOS \(coresMacOS)", "IntelHybridCores works on macOS \(coresMacOS) only")
    case .xegfx:
        guard let g = m.intelGPU else { return Loc("não há GPU Intel neste Mac", "this Mac has no Intel GPU") }
        let v = displayVersion(g.family), here = v.map { Loc(" (este é \($0))", " (this one is \($0))") } ?? Loc("")
        if i.use == .display12 && v != 12 { return Loc("só para o display 12", "for display 12 only") + here }
        if i.use == .display13 && v != 13 { return Loc("só para o display 13", "for display 13 only") + here }
        return nil }
}

// MARK: the list of arguments

private func argName(_ a: String) -> String { a.firstIndex(of: "=").map { String(a[...$0]) } ?? a }
/// nil: off. For an option with a value, the value; else "".
func argValue(_ i: ArgInfo, _ list: [String]) -> String? {
    if let n = i.name { return list.last { $0.hasPrefix(n) }.map { String($0.dropFirst(n.count)) } }
    return i.args.allSatisfy(list.contains) ? "" : nil }
/// Two options may share a name, one for each display: the one that suits this Mac speaks for it.
func argShown(_ i: ArgInfo, _ list: [String], _ m: Machine) -> String? {
    if let n = i.name, argUnfit(i, m) != nil, argInfos.contains(where: { $0.id != i.id && $0.name == n && argUnfit($0, m) == nil }) { return nil }
    return argValue(i, list) }
/// Turns an option on (with its value) or off (nil). What was there keeps its place; the rest of the list is not touched.
func argSet(_ i: ArgInfo, _ value: String?, _ list: [String]) -> [String] {
    let names = i.args.map(argName)
    guard let value else { return list.filter { a in !names.contains { $0.hasSuffix("=") ? a.hasPrefix($0) : a == $0 } } }
    var l = i.id == "gc6" ? gc6Clean(list) : list
    for a in i.name.map({ [$0 + value] }) ?? i.args {
        let n = argName(a), old = l.firstIndex { n.hasSuffix("=") ? $0.hasPrefix(n) : $0 == n }
        if let old { l[old] = a; l = l.enumerated().filter { $0.offset <= old || !(n.hasSuffix("=") ? $0.element.hasPrefix(n) : $0.element == n) }.map(\.element) } else { l.append(a) } }
    return l }
func argTypedGood(_ i: ArgInfo, _ v: String) -> Bool { i.typed.map { v.range(of: "^\($0.pattern)$", options: .regularExpression) != nil } ?? true }

/// A dash too many or too few. macOS reads "-name" as a switch and "name=value" as a value, so nobody sees "-xegfxboot=1" (issue 42).
func argDashes(_ l: [String]) -> [(wrong: String, right: String)] {
    let flags = Set(argInfos.flatMap(\.args).filter { $0.hasPrefix("-") }), ours = ["-xegfx", "-xeintelfb", "-xefb", "-nvrm", "-nvreg", "-hc"]
    return l.compactMap { a in
        if a.hasPrefix("-"), let e = a.firstIndex(of: "="), ours.contains(where: a.hasPrefix) { let n = String(a[..<e]); return (a, flags.contains(n) ? n : String(a.dropFirst())) }
        return flags.contains("-" + a) ? (a, "-" + a) : nil } }

/// Choices that work against each other, and arguments that nobody reads.
func argWarnings(_ l: [String], cores: Bool = true) -> [Loc] {
    func on(_ id: String) -> Bool { argInfos.first { $0.id == id }.map { argValue($0, l) != nil } ?? false }
    var o: [Loc] = argDashes(l).map { Loc("Ninguém lê \($0.wrong): escreva \($0.right)", "Nobody reads \($0.wrong): write \($0.right)") }; let some = muxArgs.filter(l.contains)
    if on("nvoff") && (gc6On(l) || !some.isEmpty) { o.append(Loc("Com o driver da NVIDIA desligado, o GC6 e o mux não fazem nada.", "With the NVIDIA driver off, GC6 and the mux do nothing.")) }
    if !some.isEmpty && some.count < muxArgs.count { o.append(Loc("O mux está pela metade: faltam ", "The mux is half set: missing ") + Loc(muxArgs.filter { !l.contains($0) }.joined(separator: " "))) }
    if on("hcmode") && on("hcpower") { o.append(Loc("O modo por bateria e tomada manda; o modo fixo só vale até ele agir.", "The battery and AC mode wins; the fixed mode only counts until it acts.")) }
    if on("nomodes") && on("hidpi") { o.append(Loc("Só com a resolução do firmware, as HiDPI não aparecem.", "With the firmware's resolution only, the HiDPI ones do not show up.")) }
    let hc = l.contains { $0.hasPrefix("hc") || $0.hasPrefix("-hc") }
    if on("hcoff") && l.contains(where: { ($0.hasPrefix("hc") || $0.hasPrefix("-hc")) && $0 != "-hcoff" }) { o.append(Loc("Com o IntelHybridCores desligado, as outras opções dele não valem.", "With IntelHybridCores off, its other options have no effect.")) }
    if hc && !cores { o.append(Loc("Esta EFI não tem o IntelHybridCores: as opções dos núcleos não valem.", "This EFI has no IntelHybridCores: the core options have no effect.")) }
    return o }

// MARK: the change in an EFI: only the boot arguments

struct ArgsPlan: Equatable { var from: [String], args: [String], config: Data, changes: [Loc] = [], warnings: [Loc] = []
    static func == (a: ArgsPlan, b: ArgsPlan) -> Bool { a.from == b.from && a.args == b.args && a.config == b.config } }
func argsPlan(_ data: Data, _ args: [String], cores: Bool = true) throws -> ArgsPlan {
    let (root, nvram, vars) = try openConfig(data), from = argList(vars); var log: [Loc] = []
    putArgs(args, nvram, vars, &log)
    return ArgsPlan(from: from, args: args, config: log.isEmpty ? data : try PropertyListSerialization.data(fromPropertyList: root, format: .xml, options: 0), changes: log, warnings: argWarnings(args, cores: cores)) }

/// `original` is empty when the file was edited between two changes: then only the arguments go back, not the whole file.
private struct ArgsRecord: Codable { var app = appVersion, date: String, written: String, original: String, added: [String], removed: [String]
    /// The list without what the app did to it.
    func without(_ now: [String]) -> [String] { let l = now.filter { !added.contains($0) }; return l + removed.filter { r in !l.contains { argName($0) == argName(r) } } } }
/// A backup and a record of its own, like the change for GC6, so that each can be undone alone.
extension EFIFolder {
    private var backupA: URL { oc.appendingPathComponent("config.before-boot-args.plist") }
    private var recordA: URL { oc.appendingPathComponent("boot-args.json") }
    private var record: ArgsRecord? { (try? Data(contentsOf: recordA)).flatMap { try? JSONDecoder().decode(ArgsRecord.self, from: $0) } }
    var hasCores: Bool { FileManager.default.fileExists(atPath: oc.appendingPathComponent("Kexts/" + coresKext).path) }
    var argsChanged: Bool { record != nil }
    /// Nobody touched the config.plist after the app changed the arguments.
    var argsLast: Bool { record.map { r in (try? Data(contentsOf: config)).map { sha($0) == r.written } ?? false } ?? false }

    func planArgs(_ args: [String]) throws -> ArgsPlan { try argsPlan(try Data(contentsOf: config), args, cores: hasCores) }
    func planArgsUndo() throws -> ArgsPlan {
        guard let r = record else { throw EFIError("Não há o que desfazer aqui.", "There is nothing to undo here.") }
        let now = try Data(contentsOf: config); var p = try argsPlan(now, r.without(argList(try openConfig(now).vars)), cores: hasCores)
        if sha(now) == r.written, let old = try? Data(contentsOf: backupA), sha(old) == r.original { p.config = old; p.args = argList(try openConfig(old).vars) }   // byte for byte
        return p }

    /// `expected`: the plan the person saw. If the EFI changed in between, nothing is written.
    func applyArgs(_ expected: ArgsPlan) throws {
        let now = try Data(contentsOf: config), p = try planArgs(expected.args)
        guard p == expected else { throw EFIError("A EFI mudou depois da prévia. Confira de novo.", "The EFI changed after the preview. Check it again.") }
        guard !p.changes.isEmpty else { return }
        let old = record, last = argsLast, here = argList(try openConfig(now).vars), base = old?.without(here) ?? here
        let r = ArgsRecord(date: ISO8601DateFormatter().string(from: Date()), written: sha(p.config), original: old == nil ? sha(now) : last ? old!.original : "",
                           added: p.args.filter { !base.contains($0) }, removed: base.filter { !p.args.contains($0) })
        try writeArgs(p.config, now, backup: old == nil ? now : nil, record: try JSONEncoder().encode(r)) }
    func undoArgs() throws {
        let now = try Data(contentsOf: config), p = try planArgsUndo(), whole = sha(p.config) == record?.original
        try writeArgs(p.config, now, backup: nil, record: nil)
        if whole { try? FileManager.default.removeItem(at: backupA); sync() } }   // edited since: the copy of before stays
    /// All of it or nothing: when a step fails, what was there comes back.
    private func writeArgs(_ new: Data, _ now: Data, backup: Data?, record: Data?) throws {
        let f = FileManager.default, bad = EFIError("O que foi gravado não confere.", "What was written does not match."), before = [backupA, recordA].map { ($0, try? Data(contentsOf: $0)) }
        func put(_ d: Data?, _ u: URL) throws {
            guard let d else { if f.fileExists(atPath: u.path) { try f.removeItem(at: u) }; return }
            try d.write(to: u); guard try Data(contentsOf: u) == d else { throw bad } }
        do {
            if let backup { try put(backup, backupA) }
            if let record { try put(record, recordA) }
            try new.write(to: config, options: .atomic); guard try Data(contentsOf: config) == new else { throw bad }
            if record == nil { try put(nil, recordA) }
        } catch { try? now.write(to: config); before.forEach { try? put($1, $0) }; throw error }
        sync() }
}
