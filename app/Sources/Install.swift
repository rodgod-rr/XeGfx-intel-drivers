import SwiftUI

struct InstallView: View {
    let d: Diagnosis
    @State private var folder: EFIFolder?
    @State private var o = EFIOptions()
    @State private var plan: EFIPlan?
    @State private var note = Loc("")
    @State private var failed = false
    @State private var ask = false
    @State private var extra = ""
    @State private var inEFI: [String] = []
    @State private var dropped: [Dropped] = []
    @State private var unread: [String] = []
    @State private var key = KeyState.none
    private let inUse = currentArgs()

    private var video: Module { d.modules[0] }
    private var cores: Module { d.modules[1] }
    private var nvidia: Bool { d.machine.gpus.contains { $0.vendor == "10de" } }

    var body: some View {
        ScrollViewReader { page in ScrollView {
            VStack(alignment: .leading, spacing: 16) {
                DriverBox(level: video.level) { withAnimation { page.scrollTo("stick", anchor: .top) } }
                SignBox(key: $key, step: $o.amfi)
                StickBox().id("stick")
                Text(L("EFI de teste", "Test EFI")).font(.title3.bold())
                Text(L("Prepara uma EFI de teste num pendrive. A EFI do disco interno nunca é alterada.", "Prepares a test EFI on a USB stick. The internal disk's EFI is never changed.")).foregroundStyle(.secondary)
                GroupBox(L("1. Pendrive com uma cópia da sua EFI", "1. USB stick with a copy of your EFI")) {
                    HStack {
                        Text(folder?.oc.path ?? L("Copie a EFI que funciona para um pendrive FAT32 e escolha-o aqui.", "Copy your working EFI to a FAT32 stick and choose it here.")).lineLimit(2).truncationMode(.middle)
                            .foregroundStyle(folder == nil ? .secondary : .primary)
                        Spacer()
                        Button(L("Escolher…", "Choose…"), action: choose)
                    }.padding(6)
                }
                if let f = folder {
                    if f.changed { undoBox(f) } else { options; preview(f) }
                }
                if !note.shown.isEmpty { Label(note.shown, systemImage: (failed ? Status.failure : .ok).icon).foregroundStyle((failed ? Status.failure : .ok).color).textSelection(.enabled) }
            }.padding(20)
        } }
        .onReceive(NotificationCenter.default.publisher(for: NSApplication.didBecomeActiveNotification)) { _ in readDropped() }
        .onAppear {
            readDropped()
            if o.nvidiaPath == nil { o.nvidiaPath = nvidiaPath(); o.nvidiaOff = nvidia; o.video = [.recommended, .reported].contains(video.level); o.cores = cores.level == .recommended; o.rescue = video.level != .unsupported }
            let a = CommandLine.arguments
            if folder == nil, let i = a.firstIndex(of: "--efi-folder"), i + 1 < a.count { open(URL(fileURLWithPath: a[i + 1])) }
        }
    }

    private var options: some View {
        GroupBox(L("2. O que preparar", "2. What to prepare")) {
            VStack(alignment: .leading, spacing: 10) {
                module(video, $o.video, L("Vídeo Intel: XeGfx", "Intel graphics: XeGfx"))
                if o.video && nvidia {
                    Toggle(L("Desligar o driver da NVIDIA neste teste (recomendado no primeiro)", "Turn the NVIDIA driver off for this test (recommended for the first one)"), isOn: bind($o.nvidiaOff)).padding(.leading, 20) }
                module(cores, $o.cores, L("Núcleos P e E: IntelHybridCores", "P and E cores: IntelHybridCores"))
                Toggle(isOn: bind($o.rescue)) { VStack(alignment: .leading, spacing: 1) {
                    Text(L("Socorro no menu do OpenCore", "Rescue in the OpenCore menu")).bold()
                    Text(L("Duas entradas: desligar o driver XeGfx se o Mac não subir, e ligá-lo de novo.", "Two entries: turn the XeGfx driver off if the Mac does not start, and turn it on again.")).font(.callout).foregroundStyle(.secondary) } }
                VStack(alignment: .leading, spacing: 1) {
                    Toggle(isOn: bind($o.anchor)) { Text(L("Assinatura com o AMFI ligado: AMFIAnchor, do b00t0x", "Signature with AMFI on: AMFIAnchor, by b00t0x")).bold() }.disabled(key == .none)
                    Text(key == .none ? L("Crie antes a chave deste Mac, acima.", "Make this Mac's key first, above.") : amfiText).font(.callout).foregroundStyle(.secondary).padding(.leading, 20) }
                Divider()
                HStack {
                    Text(L("Outras kexts", "Other kexts")).bold(); Spacer()
                    Button(L("Abrir a pasta", "Open the folder")) { try? FileManager.default.createDirectory(at: kextFolder, withIntermediateDirectories: true); NSWorkspace.shared.open(kextFolder) }
                }
                Text(L("Coloque kexts nessa pasta e volte aqui. O app as põe na EFI de teste, na ordem certa.", "Put kexts in that folder and come back. The app adds them to the test EFI, in the right order.")).font(.callout).foregroundStyle(.secondary)
                ForEach(dropped) { k in
                    Toggle(isOn: bind(Binding(get: { o.kexts.contains(k) }, set: { v in o.kexts = dropped.filter { $0 == k ? v : o.kexts.contains($0) } }))) {
                        Text(k.name) + Text("  \(k.bundles[0].version)").foregroundColor(.secondary) }
                }
                if !unread.isEmpty { Text(L("Não são kexts completas: ", "Not complete kexts: ") + unread.joined(separator: ", ")).font(.callout).foregroundStyle(.orange) }
                Divider()
                HStack {
                    Text("Boot-args").bold(); Spacer()
                    Button(L("Trazer os deste Mac", "Bring the ones in use here")) { for a in missing { set(a, true) }; refresh() }.disabled(missing.isEmpty)
                }
                Text(L("Desmarcar tira da EFI de teste. Os que você já usa ficam.", "Clearing one takes it out of the test EFI. The ones you already use stay.")).font(.callout).foregroundStyle(.secondary)
                ForEach(rows, id: \.self) { a in
                    Toggle(isOn: bind(Binding(get: { planned.contains(a) }, set: { set(a, $0) }))) {
                        Text(a).font(.system(.callout, design: .monospaced)) + Text("  " + (argText(a)?.shown ?? "") + (missing.contains(a) ? L(" · em uso neste Mac", " · in use on this Mac") : "")).foregroundColor(.secondary)
                    }.disabled(o.video && ["-xegfxteste", "xegfxboot=1"].contains(a) || o.anchor && amfiIsOff([a]))
                }
                HStack {
                    TextField(L("Outro boot-arg", "Another boot argument"), text: $extra).onSubmit(addExtra).frame(width: 260).disableAutocorrection(true)
                    Button(L("Acrescentar", "Add"), action: addExtra).disabled(extra.trimmingCharacters(in: .whitespaces).isEmpty)
                }
            }.padding(6).frame(maxWidth: .infinity, alignment: .leading)
        }
    }
    private var amfiText: String { switch o.amfi {
        case .notYet: L("O amfi_get_out_of_my_way fica por enquanto. O app o tira depois do passo 3.", "amfi_get_out_of_my_way stays for now. The app takes it out after step 3.")
        case .blocked(let l): L("O amfi_get_out_of_my_way fica: com o AMFI ligado, estes seriam recusados: ", "amfi_get_out_of_my_way stays: with AMFI on, these would be refused: ") + l.joined(separator: ", ")
        case .ready: L("Tudo confirmado neste Mac: o app tira o amfi_get_out_of_my_way desta EFI.", "All confirmed on this Mac: the app takes amfi_get_out_of_my_way out of this EFI.") } }
    // boot arguments: what the EFI has, what this Mac uses now, and what the two projects offer
    private var planned: [String] { plan?.args ?? [] }
    private var missing: [String] { inUse.filter { a in !planned.contains(a) && !o.remove.contains(a) && !(o.video && forOtherGPUDriver(a)) && !(o.video && o.nvidiaOff && ["nvfb=", "nvaccel="].contains { a.hasPrefix($0) }) } }
    private var rows: [String] {
        var r: [String] = []
        for a in inEFI.filter({ !(o.video && forOtherGPUDriver($0)) }) + planned + missing + o.remove.sorted() + bootOptions.filter({ $0.cores ? o.cores : o.video }).map(\.id) where !r.contains(a) { r.append(a) }
        return r }
    private func set(_ a: String, _ on: Bool) {
        if on { o.remove.remove(a); if !inEFI.contains(a) || !planned.contains(a) { o.args = setArg(o.args.filter { $0 != a }, a) } }
        else { o.args.removeAll { $0 == a }; if inEFI.contains(a) || inUse.contains(a) { o.remove.insert(a) } } }
    /// New kexts come in already chosen: the person put them there for this.
    private func readDropped() {
        let r = readKextFolder(kextFolder), old = dropped; unread = r.bad
        guard r.good != old else { return }
        dropped = r.good; o.kexts = r.good.filter { k in !old.contains { $0.id == k.id } || o.kexts.contains { $0.id == k.id } }; refresh() }
    private func addExtra() {
        for a in extra.split(separator: " ").map(String.init) { set(a, true) }
        extra = ""; refresh() }

    private func module(_ m: Module, _ on: Binding<Bool>, _ title: String) -> some View {
        VStack(alignment: .leading, spacing: 2) {
            HStack { Toggle(isOn: bind(on)) { Text(title).bold() }.disabled(m.level == .unsupported); Spacer(); Text(m.level.label).font(.callout.bold()).foregroundStyle(m.level.color) }
            Text(m.reason.shown).font(.callout).foregroundStyle(.secondary).padding(.leading, 20)
        }
    }
    /// Every change of an option makes the list again.
    private func bind(_ b: Binding<Bool>) -> Binding<Bool> { Binding(get: { b.wrappedValue }, set: { b.wrappedValue = $0; refresh() }) }

    private func preview(_ f: EFIFolder) -> some View {
        GroupBox(L("3. O que vai mudar", "3. What will change")) {
            VStack(alignment: .leading, spacing: 6) {
                if let p = plan {
                    if p.changes.isEmpty { Text(L("Nada: esta EFI já está assim.", "Nothing: this EFI is already like this.")).foregroundStyle(.secondary) }
                    ForEach(Array(p.changes.enumerated()), id: \.offset) { _, c in Text("• " + c.shown).font(.callout).textSelection(.enabled).fixedSize(horizontal: false, vertical: true) }
                    HStack {
                        Text(L("O config.plist original fica guardado ao lado, para desfazer.", "The original config.plist stays beside it, for undo.")).font(.callout).foregroundStyle(.secondary)
                        Spacer()
                        Button(L("Preparar o pendrive…", "Prepare the stick…")) { ask = true }.disabled(p.changes.isEmpty)
                    }.padding(.top, 6)
                }
            }.padding(6).frame(maxWidth: .infinity, alignment: .leading)
        }
        .confirmationDialog(L("Mudar a EFI em \(f.oc.path)?", "Change the EFI in \(f.oc.path)?"), isPresented: $ask) { Button(L("Preparar", "Prepare")) { apply(f) } }
    }
    private func undoBox(_ f: EFIFolder) -> some View {
        GroupBox(L("Esta EFI já foi preparada pelo app", "The app has prepared this EFI")) {
            VStack(alignment: .leading, spacing: 8) {
                Text(L("Se escolheu o XeGfx, instale também o driver, pelo guia, no boot normal. Depois, reinicie pelo pendrive. Se a tela ficar preta, desligue e ligue sem ele.",
                       "If you chose XeGfx, also install the driver, following the guide, on the normal boot. Then restart from the stick. If the screen stays black, power off and start without it."))
                    .fixedSize(horizontal: false, vertical: true)
                Text(L("Na EFI do disco, confira se NVRAM > Delete tem boot-args. Sem isso, o boot normal herda os argumentos do pendrive.",
                       "In the disk's EFI, check that NVRAM > Delete lists boot-args. Without it, the normal boot inherits the stick's arguments.")).foregroundStyle(.orange).fixedSize(horizontal: false, vertical: true)
                HStack {
                    Link(L("Abrir o guia do driver", "Open the driver guide"), destination: URL(string: "https://github.com/rodgod-rr/XeGfx-intel-drivers/blob/main/docs/INSTALL.md")!)
                    Spacer()
                    Button(L("Desfazer tudo", "Undo everything")) { act(Loc("Desfeito: a EFI voltou ao original.", "Undone: the EFI is back to the original.")) { try f.undo() }; refresh() }
                }
            }.padding(6)
        }
    }

    private func choose() {
        let p = NSOpenPanel(); p.canChooseDirectories = true; p.canChooseFiles = false; p.directoryURL = URL(fileURLWithPath: "/Volumes")
        p.message = L("Escolha o pendrive, ou a pasta EFI dele", "Choose the USB stick, or its EFI folder")
        if p.runModal() == .OK, let u = p.url { open(u) }
    }
    private func open(_ u: URL) { folder = nil; plan = nil; act(Loc("")) { folder = try EFIFolder(u); inEFI = folder?.bootArgs ?? []; o.args = []; o.remove = [] }; if folder != nil { refresh() } }
    private func refresh() {
        guard let f = folder, !f.changed else { plan = nil; return }
        o.args = o.args.filter { a in bootOptions.first { $0.id == a }.map { $0.cores ? o.cores : o.video } ?? true }   // no option of a module that is off
        do { plan = try f.plan(o); if failed { note = Loc(""); failed = false } } catch { plan = nil; fail(error) }
    }
    private func apply(_ f: EFIFolder) {
        guard let p = plan else { return }
        act(Loc("Pronto: o pendrive está preparado.", "Done: the stick is prepared.")) { try f.apply(o, expected: p) }; if f.changed { plan = nil }
    }
    private func act(_ ok: Loc, _ f: () throws -> Void) { do { try f(); note = ok; failed = false } catch { fail(error) } }
    private func fail(_ e: Error) { note = (e as? EFIError)?.text ?? Loc(e.localizedDescription); failed = true }
}

/// The driver itself: installed version, newest release, install, remove.
struct DriverBox: View {
    let level: Level, makeStick: () -> Void
    @AppStorage("stickDate") private var stickDate = 0.0
    private var recent: Bool { Date().timeIntervalSince1970 - stickDate < 86400 }
    @State private var installed = installedDriver()
    @State private var off = driverKeptOff()
    @State private var how = Signing.refused
    @State private var latest: Release?
    @State private var busy = Loc("")
    @State private var note = Loc("")
    @State private var failed = false
    @State private var ask = false
    @State private var askRemove = false
    @AppStorage("signer") private var signer = ""

    private var ready: Bool { switch how { case .adHoc: true; case .appKey: true; case .own: !signer.isEmpty && FileManager.default.isReadableFile(atPath: signer); case .refused: false } }
    private var verb: String { switch installed {
        case .none: L("Instalar a \(latest!.version)…", "Install \(latest!.version)…")
        case .release(let v): v == latest!.version ? L("Instalar de novo…", "Install again…") : isNewer(latest!.version, than: v) ? L("Atualizar para a \(latest!.version)…", "Update to \(latest!.version)…") : L("Voltar para a \(latest!.version)…", "Go back to \(latest!.version)…")
        case .build: L("Trocar pela \(latest!.version)…", "Replace with \(latest!.version)…") } }

    var body: some View {
        GroupBox(L("Driver de vídeo XeGfx", "XeGfx graphics driver")) {
            VStack(alignment: .leading, spacing: 8) {
                HStack {
                    Text(L("Instalado: ", "Installed: ") + installed.shown + (latest.map { L("  ·  Disponível: ", "  ·  Available: ") + $0.version } ?? ""))
                    Spacer()
                    if !busy.shown.isEmpty { ProgressView().controlSize(.small); Text(busy.shown).font(.callout) }
                    else if latest == nil { Button(L("Procurar atualização", "Check for updates"), action: check) }
                    else { Button(verb) { ask = true }.disabled(!ready || level == .unsupported) }
                    if installed != .none && busy.shown.isEmpty { Button(L("Remover…", "Remove…")) { askRemove = true } }
                }
                if off && installed != .none {
                    HStack { warn(L("O driver está desligado, pelo socorro ou depois de partidas que falharam.", "The driver is off, by the rescue entry or after failed starts."))
                        Spacer(); Button(L("Ligar de novo…", "Turn on again…"), action: turnOn).disabled(!busy.shown.isEmpty) } }
                if latest != nil {
                    if case .build = installed { warn(L("Este driver foi compilado aqui e pode ser mais novo que o publicado.", "This driver was built here and may be newer than the published one.")) }
                    switch how {
                    case .adHoc: EmptyView()
                    case .appKey: Text(L("Será assinado com a chave deste Mac.", "It will be signed with this Mac's key.")).font(.callout).foregroundStyle(.secondary)
                    case .refused: warn(L("O AMFI deste Mac recusaria o driver, e a tela poderia ficar preta. É preciso o AMFIPass, ou o AMFI desligado.", "This Mac's AMFI would refuse the driver, and the screen could stay black. AMFIPass, or AMFI turned off, is needed."))
                    case .own(let n):
                        HStack {
                            warn(L("Este Mac só aceita assinatura própria (\(n)). O botão de instalar só acende depois que você escolher o script que assina.", "This Mac accepts only its own signature (\(n)). The install button stays off until you choose the script that signs."))
                            Spacer(); Button(signer.isEmpty ? L("Escolher script…", "Choose script…") : (signer as NSString).lastPathComponent, action: chooseSigner)
                        }
                    }
                }
                if !note.shown.isEmpty { Label(note.shown, systemImage: (failed ? Status.failure : .ok).icon).foregroundStyle((failed ? Status.failure : .ok).color).font(.callout).textSelection(.enabled).fixedSize(horizontal: false, vertical: true) }
            }.padding(6).frame(maxWidth: .infinity, alignment: .leading)
        }
        .confirmationDialog(latest.map { L("Instalar o XeGfx \($0.version)?", "Install XeGfx \($0.version)?") } ?? "", isPresented: $ask) {
            if !recent { Button(L("Criar pendrive de socorro antes", "Create a rescue stick first"), action: makeStick) }
            Button(recent ? L("Instalar", "Install") : L("Instalar sem o pendrive", "Install without the stick"), action: install) } message: {
            Text((stickDate == 0 ? L("Quer gravar um pendrive de socorro antes? Se o Mac não subir com o driver novo, é por ele que se volta. ", "Do you want to make a rescue stick first? If the Mac does not start with the new driver, it is the way back. ")
                  : L("Último pendrive de socorro: ", "Last rescue stick: ") + Date(timeIntervalSince1970: stickDate).formatted(date: .abbreviated, time: .shortened) + (recent ? ". " : L(". Quer gravar um novo antes? ", ". Do you want to make a new one first? "))) +
            L("O script do próprio XeGfx guarda o que havia antes. O driver só age com uma EFI preparada para ele. Vale depois de reiniciar.",
                   "XeGfx's own script keeps what was there before. The driver acts only with an EFI prepared for it. It takes effect after a restart.")) }
        .confirmationDialog(L("Remover o driver XeGfx?", "Remove the XeGfx driver?"), isPresented: $askRemove) { Button(L("Remover", "Remove"), role: .destructive, action: remove) } message: {
            Text(L("Se este Mac inicia por uma EFI do XeGfx, a GPU Intel fica sem aceleração até trocar a EFI.", "If this Mac starts from an XeGfx EFI, the Intel GPU has no acceleration until the EFI is changed.")) }
    }
    private func warn(_ s: String) -> some View { Label(s, systemImage: Status.warning.icon).foregroundStyle(.orange).font(.callout).fixedSize(horizontal: false, vertical: true) }
    private func chooseSigner() {
        let p = NSOpenPanel(); p.canChooseFiles = true; p.message = L("Script que assina: recebe os arquivos como argumentos e roda como administrador", "Signing script: it gets the files as arguments and runs as administrator")
        if p.runModal() == .OK, let u = p.url { signer = u.path } }
    private func work(_ b: Loc, _ f: @escaping () async throws -> Loc) {
        busy = b; note = Loc("")
        Task { @MainActor in
            do { note = try await f(); failed = false } catch { note = (error as? EFIError)?.text ?? Loc(error.localizedDescription); failed = true }
            busy = Loc(""); installed = installedDriver(); off = driverKeptOff() } }
    private func check() { work(Loc("Procurando…", "Checking…")) {
        how = await Task.detached { readSigning() }.value; let r = try await latestRelease(); latest = r
        if case .release(r.version) = installed { return Loc("Você já tem a última versão.", "You have the latest version.") }; return Loc("") } }
    private func install() { guard let r = latest else { return }
        let s: String? = how == .adHoc ? nil : how == .appKey ? keyHome + "/sign.sh" : signer, prompt = L("O XeGfx Setup vai instalar o driver \(r.version).", "XeGfx Setup will install driver \(r.version).")
        work(Loc("Baixando…", "Downloading…")) {
            let z = try await download(r); busy = Loc("Instalando, leva uns minutos…", "Installing, this takes a few minutes…")
            _ = try await Task.detached { try asRoot(installScript(zip: z.path, release: r, signer: s), prompt: prompt) }.value
            return Loc("Instalado. Reinicie para usar.", "Installed. Restart to use it.") } }
    private func turnOn() { let prompt = L("O XeGfx Setup vai ligar o driver de novo.", "XeGfx Setup will turn the driver on again.")
        work(Loc("Ligando…", "Turning on…")) { _ = try await Task.detached { try asRoot(turnOnScript, prompt: prompt) }.value; return Loc("Pronto. Vale no próximo boot.", "Done. It takes effect at the next start.") } }
    private func remove() { let prompt = L("O XeGfx Setup vai remover o driver.", "XeGfx Setup will remove the driver.")
        work(Loc("Removendo…", "Removing…")) { _ = try await Task.detached { try asRoot(removeScript, prompt: prompt) }.value; return Loc("Removido. Reinicie.", "Removed. Restart.") } }
}
