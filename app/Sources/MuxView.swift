import SwiftUI

/// Moves the panel and asks, in a window of its own, whether it can be seen. The way back never depends on this app.
@MainActor final class MuxSwitch: ObservableObject {
    static let shared = MuxSwitch()
    /// The tests put a pretended driver here.
    static var read = readMux, root: (String, String) throws -> String = { try asRoot($0, prompt: $1) }
    @Published private(set) var state = read()
    @Published private(set) var busy = false
    @Published private(set) var note = Loc("")
    @Published private(set) var failed = false
    private(set) var question: NSPanel?
    /// What the question shows: the question, the wait for the change, or that the display went back because nobody answered.
    enum Stage { case asking, going, unanswered }
    @Published private(set) var stage = Stage.asking
    private var said: Bool?
    private var viewers = 0, timer: Timer?, folder: URL?, moved: NSObjectProtocol?, asked = false

    func open() { viewers += 1; watch() }
    func forget() { if !busy { note = Loc(""); failed = false } }
    func close() { viewers = max(0, viewers - 1); watch() }
    private func watch() {
        guard viewers > 0 || busy else { timer?.invalidate(); timer = nil; return }
        look(); guard timer == nil else { return }
        let t = Timer(timeInterval: 1, repeats: true) { _ in MainActor.assumeIsolated { MuxSwitch.shared.look() } }
        RunLoop.main.add(t, forMode: .common); timer = t }
    private func look() {
        let s = Self.read(); if s != state { state = s }
        if busy, folder != nil, !asked, s?.place == .trying, s?.lit == 1 { ask() } }

    func move(_ to: MuxPlace) {
        guard !busy else { return }
        dismiss(); busy = true; asked = false; said = nil; note = Loc(""); failed = false
        var answer: String?
        if to == .nvidia {
            let d = FileManager.default.temporaryDirectory.appendingPathComponent("xegfx-mux-" + UUID().uuidString)
            do { try FileManager.default.createDirectory(at: d, withIntermediateDirectories: true, attributes: [.posixPermissions: 0o700]) } catch { busy = false; note = Loc(error.localizedDescription); failed = true; return }
            folder = d; answer = d.appendingPathComponent("answer").path }
        watch()
        let script = muxScript(to, answer: answer), prompt = to == .nvidia ? L("O XeGfx Setup vai passar a tela do notebook para a NVIDIA.", "XeGfx Setup will move the built-in display to the NVIDIA GPU.")
            : L("O XeGfx Setup vai trazer a tela do notebook para a Intel.", "XeGfx Setup will bring the built-in display back to the Intel GPU.")
        let root = Self.root
        Task { @MainActor in
            var late = false
            do { let out = try await Task.detached { try root(script, prompt) }.value, r = muxResult(out, to: to); note = r.text; failed = !r.ok; late = said == nil && muxUnanswered(out) }
            catch { note = (error as? EFIError)?.text ?? Loc(error.localizedDescription); failed = true }
            if late, question != nil { stage = .unanswered; place(); question?.makeKeyAndOrderFront(nil) }   // who did not answer has to know why it changed
            else if question != nil { stage = .going; try? await Task.sleep(nanoseconds: 1_500_000_000); dismiss() }   // not while the displays are changing: see dismiss
            if let f = folder { try? FileManager.default.removeItem(at: f); folder = nil }
            busy = false; watch()
            if failed, viewers == 0, !note.e.hasPrefix("Cancelled") { (NSApp.delegate as? AppDelegate)?.showMux() } }   // started from the menu bar, whose window is closed by now
    }
    /// NullMoth's two kexts from the XeGfx zip in place of the ones installed, or back again. Both take effect at the next start.
    func kexts(_ put: Bool, signer: String) {
        guard !busy else { return }
        busy = true; note = Loc("Baixando e instalando, leva uns minutos…", "Downloading and installing, this takes a few minutes…"); failed = false
        let ask = put ? L("O XeGfx Setup vai trocar duas kexts do NullMoth.", "XeGfx Setup will replace two of NullMoth's kexts.") : L("O XeGfx Setup vai repor as kexts do NullMoth.", "XeGfx Setup will put NullMoth's kexts back.")
        Task { @MainActor in
            do {
                if put {
                    let how = await Task.detached { readSigning() }.value; let own: String?
                    switch how { case .adHoc: own = nil; case .appKey: own = keyHome + "/sign.sh"
                    case .own where FileManager.default.isReadableFile(atPath: signer): own = signer
                    case .own: throw EFIError("Escolha antes, na aba Instalar, o script que assina neste Mac.", "First choose this Mac's signing script, in the Install tab.")
                    case .refused: throw EFIError("O AMFI deste Mac recusaria estas kexts. Nada mudou.", "This Mac's AMFI would refuse these kexts. Nothing changed.") }
                    let r = try await latestRelease()
                    guard isNewer(r.version, than: "0.2.9") else { throw EFIError("A última versão publicada, \(r.version), ainda não traz estas kexts.", "The newest release, \(r.version), does not have these kexts yet.") }
                    let z = try await download(r); _ = try await Task.detached { try asRoot(installScript(zip: z.path, release: r, signer: own, action: "mux"), prompt: ask) }.value
                } else { _ = try await Task.detached { try asRoot(muxBackScript, prompt: ask) }.value }
                note = put ? Loc("Instaladas. Reinicie.", "Installed. Restart.") : Loc("Repostas. Reinicie.", "Put back. Restart.")
            } catch { note = (error as? EFIError)?.text ?? Loc(error.localizedDescription); failed = true }
            busy = false; watch() }
    }
    /// A window closed in the same moment as the display changed stayed on the screen (25/12, macOS 26.7.3), so this looks again.
    func dismiss() {
        if let m = moved { NotificationCenter.default.removeObserver(m); moved = nil }
        guard let p = question else { return }
        question = nil; let n = CGWindowID(max(0, p.windowNumber)); p.close()
        for s in [1.0, 3.0] { DispatchQueue.main.asyncAfter(deadline: .now() + s) { MainActor.assumeIsolated { if MuxSwitch.onScreen(n) { NSLog("Mux Switch: the question was still on the screen, closed again"); p.orderFrontRegardless(); p.orderOut(nil) } } } }
    }
    static func onScreen(_ n: CGWindowID) -> Bool { (CGWindowListCopyWindowInfo([.optionIncludingWindow], n) as? [[String: Any]])?.first?[kCGWindowIsOnscreen as String] as? Bool ?? false }
    func answer(_ stay: Bool) { said = stay; stage = .going; if let f = folder { try? (stay ? "stay\n" : "back\n").write(to: f.appendingPathComponent("answer"), atomically: true, encoding: .utf8) } }

    /// On the built-in display: only who sees it there can press the button. Neither button answers to Return.
    private func ask() {
        asked = true; stage = .asking
        let p = NSPanel(contentRect: NSRect(x: 0, y: 0, width: 420, height: 190), styleMask: [.titled, .nonactivatingPanel], backing: .buffered, defer: false)
        p.title = "Mux Switch"; p.level = .floating; p.isReleasedWhenClosed = false; p.hidesOnDeactivate = false; p.animationBehavior = .none; p.collectionBehavior = [.canJoinAllSpaces, .fullScreenAuxiliary]
        let h = NSHostingController(rootView: MuxQuestion(until: Date().addingTimeInterval(28))); p.contentViewController = h; p.setContentSize(h.view.fittingSize); question = p; place()
        moved = NotificationCenter.default.addObserver(forName: NSApplication.didChangeScreenParametersNotification, object: nil, queue: .main) { _ in MainActor.assumeIsolated { MuxSwitch.shared.place() } }
        NSApp.activate(ignoringOtherApps: true); p.makeKeyAndOrderFront(nil)
    }
    private func place() {
        guard let p = question else { return }
        let s = NSScreen.screens.first { ($0.deviceDescription[NSDeviceDescriptionKey("NSScreenNumber")] as? NSNumber).map { CGDisplayIsBuiltin($0.uint32Value) != 0 } ?? false } ?? NSScreen.main
        guard let v = s?.visibleFrame else { return }
        p.setFrameOrigin(NSPoint(x: v.midX - p.frame.width / 2, y: v.midY - p.frame.height / 2)) }
}

struct MuxQuestion: View {
    let until: Date
    @ObservedObject private var m = MuxSwitch.shared
    var body: some View {
        TimelineView(.periodic(from: .now, by: 1)) { t in
            let s = max(0, Int(until.timeIntervalSince(t.date).rounded()))
            VStack(alignment: .leading, spacing: 12) {
                if m.stage == .unanswered {
                    Text(L("A tela voltou para a Intel", "The display went back to the Intel GPU")).font(.title3.bold())
                    grey(L("Não houve resposta em 30 segundos. Para usar a NVIDIA, ative o mux de novo e clique em Ficar na NVIDIA.", "There was no answer in 30 seconds. To use the NVIDIA GPU, turn the mux on again and click Stay on NVIDIA."))
                    Spacer(minLength: 0); HStack { Spacer(); Button("OK") { m.dismiss() }.keyboardShortcut(.defaultAction) }.controlSize(.large)
                } else {
                    Text(L("A tela está na NVIDIA. Está tudo certo?", "The display is on the NVIDIA GPU. Is everything right?")).font(.title3.bold()).fixedSize(horizontal: false, vertical: true)
                    if m.stage == .asking && s > 0 {
                        grey(L("Sem resposta em \(s) s, ela volta para a Intel sozinha.", "Without an answer in \(s) s, it goes back to the Intel GPU by itself."))
                        Spacer(minLength: 0); HStack { Button(L("Voltar para a Intel", "Go back to Intel")) { m.answer(false) }; Spacer(); Button(L("Ficar na NVIDIA", "Stay on NVIDIA")) { m.answer(true) } }.controlSize(.large)
                    } else { HStack { ProgressView().controlSize(.small); Text(L("Um instante…", "One moment…")) }; Spacer(minLength: 0) }   // too late to answer, or answered
                }
            }.padding(20).frame(width: 420, height: 170, alignment: .topLeading)
        }
    }
    private func grey(_ s: String) -> some View { Text(s).monospacedDigit().foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true) }
}

struct MuxView: View {
    @ObservedObject private var m = MuxSwitch.shared
    @ObservedObject private var lang = BarPrefs.shared
    @AppStorage("signer") private var signer = ""
    @State private var ask = false
    @State private var askBack = false
    private let args = currentArgs(), tool = muxToolReady()

    var body: some View {
        let needs = muxNeeds(m.state, args: args, tool: tool), there = m.state?.place == .nvidia
        ScrollView {
            VStack(alignment: .leading, spacing: 18) {
                GroupBox {
                    VStack(alignment: .leading, spacing: 10) {
                        MuxCard()
                        Text(L("Beta: testado em um notebook só. A tela apaga por alguns segundos na troca, e um reinício sempre começa na Intel.",
                               "Beta: tested on one laptop only. The display goes dark for a few seconds, and a restart always begins on the Intel GPU.")).font(.callout).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
                    }.padding(6)
                }
                if !needs.isEmpty { GroupBox(L("O que falta para ativar", "What is missing to turn it on")) {
                    VStack(alignment: .leading, spacing: 10) { ForEach(Array(needs.enumerated()), id: \.offset) { _, n in need(n) } }.padding(6).frame(maxWidth: .infinity, alignment: .leading) } }
                if FileManager.default.fileExists(atPath: muxCopy) && !there {
                    HStack { Text(L("As kexts do NullMoth de antes estão guardadas.", "NullMoth's earlier kexts are kept.")).foregroundStyle(.secondary); Spacer(); Button(L("Repor…", "Put back…")) { askBack = true }.disabled(m.busy) } }
                if m.state != nil { BarOptions(L("Mostrar a NVIDIA na barra de menus", "Show the NVIDIA GPU in the menu bar"), .rtx) }
            }.padding(20)
        }.onAppear { m.open() }.onDisappear { m.close() }
        .confirmationDialog(L("Trocar duas kexts do NullMoth?", "Replace two of NullMoth's kexts?"), isPresented: $ask) { Button(L("Trocar", "Replace")) { m.kexts(true, signer: signer) } } message: {
            Text(L("NVRM e NVRMFB saem, com cópia guardada, e entram as nossas. São uma beta, testada em um notebook. Vale depois de reiniciar. Tenha um pendrive que inicie este Mac.",
                   "NVRM and NVRMFB are kept as a copy and ours take their place. This is a beta, tested on one laptop. It takes effect after a restart. Have a USB stick that starts this Mac.")) }
        .confirmationDialog(L("Repor as kexts do NullMoth?", "Put NullMoth's kexts back?"), isPresented: $askBack) { Button(L("Repor", "Put back")) { m.kexts(false, signer: signer) } }
    }
    @ViewBuilder private func need(_ n: MuxNeed) -> some View {
        switch n {
        case .bootArgs(let a):
            VStack(alignment: .leading, spacing: 4) {
                HStack { line(L("Boot-args na EFI, e reiniciar:", "Boot arguments in the EFI, and a restart:")); Spacer()
                    Button(L("Copiar", "Copy")) { NSPasteboard.general.clearContents(); NSPasteboard.general.setString(a.joined(separator: " "), forType: .string) } }
                Text(a.joined(separator: " ")).font(.system(.callout, design: .monospaced)).textSelection(.enabled).padding(.leading, 26)
                if a.contains("nvrmacpibl=1") { Text(L("Teste antes pelo pendrive: o nvrmacpibl=1 trava a partida em alguns notebooks.", "Try them from the USB stick first: nvrmacpibl=1 stops some laptops from starting.")).font(.callout).foregroundStyle(.orange).padding(.leading, 26).fixedSize(horizontal: false, vertical: true) }
            }
        case .kexts:
            VStack(alignment: .leading, spacing: 4) {
                HStack { line(L("As kexts do NullMoth que acendem a tela, no lugar das oficiais.", "NullMoth's kexts that light the display, in place of the official ones.")); Spacer()
                    Button(L("Instalar…", "Install…")) { ask = true }.disabled(m.busy) }
                Text(L("Modificadas por nós a partir do NullMoth 3.4.1. Se atualizar o NullMoth, instale-as de novo.", "Changed by us from NullMoth 3.4.1. After a NullMoth update, install them again.")).font(.callout).foregroundStyle(.secondary).padding(.leading, 26).fixedSize(horizontal: false, vertical: true) }
        case .oldTool: line(L("O driver XeGfx 0.3.0 ou mais novo: atualize na aba Instalar.", "XeGfx driver 0.3.0 or newer: update it in the Install tab."))
        case .notHybrid: line(L("Este notebook não mostrou um mux que se possa mover, ou a BIOS não está no modo híbrido.", "This laptop showed no mux that can be moved, or its firmware is not in hybrid mode."))
        case .notReady: line(L("O macOS ainda não assumiu a tela: espere um instante.", "macOS has not taken the display yet: wait a moment."))
        case .panelNotWaited: line(L("O driver da NVIDIA não está à espera da tela. Um reinício costuma resolver.", "The NVIDIA driver is not waiting for the display. A restart usually puts it right."))
        }
    }
    private func line(_ s: String) -> some View { HStack(alignment: .firstTextBaseline, spacing: 8) { Image(systemName: Status.warning.icon).foregroundStyle(.orange).frame(width: 18); Text(s).fixedSize(horizontal: false, vertical: true) } }
}

/// Where the built-in display is, and the button that moves it.
struct MuxCard: View {
    var small = false
    @ObservedObject private var m = MuxSwitch.shared
    @ObservedObject private var lang = BarPrefs.shared
    private let args = currentArgs(), tool = muxToolReady()
    var body: some View {
        let needs = muxNeeds(m.state, args: args, tool: tool), there = m.state?.place == .nvidia
        VStack(alignment: .leading, spacing: 10) {
            HStack(spacing: 12) {
                Image(systemName: "laptopcomputer").font(small ? .title : .largeTitle).foregroundStyle(there ? .green : .blue)
                VStack(alignment: .leading) { Text(title).font(.title3.bold()); Text(sub).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true) }
                Spacer()
                if m.busy { ProgressView().controlSize(.small) }
                else if there { Button(L("Desativar o mux", "Turn the mux off")) { m.move(.intel) }.controlSize(small ? .regular : .large) }
                else { Button(L("Ativar o mux", "Turn the mux on")) { m.move(.nvidia) }.controlSize(small ? .regular : .large).disabled(!needs.isEmpty) }
            }
            if !m.note.shown.isEmpty { Label(m.note.shown, systemImage: (m.failed ? Status.failure : .ok).icon).foregroundStyle((m.failed ? Status.failure : .ok).color).font(.callout).textSelection(.enabled).fixedSize(horizontal: false, vertical: true) }
            if small && !needs.isEmpty && !there && !m.busy {
                HStack { Label(L("Falta algo para ativar.", "Something is missing to turn it on."), systemImage: Status.warning.icon).foregroundStyle(.orange).font(.callout); Spacer()
                    Button(L("Ver o que falta…", "See what is missing…")) { (NSApp.delegate as? AppDelegate)?.showMux() } } }
        }
    }
    private var title: String { switch m.state?.place {
        case .nvidia: L("Tela do notebook: na NVIDIA", "Built-in display: on NVIDIA"); case .trying, .changing: L("Trocando…", "Changing…")
        default: L("Tela do notebook: na Intel", "Built-in display: on Intel") } }
    private var sub: String { m.state?.place == .nvidia ? L("Mais desempenho em jogos, e mais consumo.", "More speed in games, and more power used.")
        : L("Menos consumo: a NVIDIA pode dormir quando nada a usa.", "Less power used: the NVIDIA GPU can sleep when nothing uses it.") }
}
