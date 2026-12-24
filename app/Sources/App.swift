import SwiftUI

@main enum Entry {
    static func main() {
        let a = CommandLine.arguments
        if a.contains("--metal-test") { exit(metalTest()) }
        if a.contains("--json") { print(String(decoding: machineJSON(diagnose()), as: UTF8.self)); return }
        if a.contains("--report") { print(reportText(diagnose()), terminator: ""); return }
        if let i = a.firstIndex(of: "--monitor") { monitorText(i + 1 < a.count ? Int(a[i + 1]) ?? 3 : 3); return }
        if a.contains("--key") { exit(keyCommand(make: a.contains("--make"))) }
        if a.contains("--update") { exit(updateCommand()) }
        if let i = a.firstIndex(of: "--install-script") { exit(installScriptCommand(Array(a[(i + 1)...]))) }
        if let i = a.firstIndex(of: "--stick") { exit(stickCommand(Array(a[(i + 1)...]))) }
        if let i = a.firstIndex(of: "--efi") { exit(efiCommand(Array(a[(i + 1)...]))) }
        if let i = a.firstIndex(of: "--bar-image"), i + 1 < a.count { MainActor.assumeIsolated { barPicture(a[i + 1]) }; return }
        MainActor.assumeIsolated {
            let app = NSApplication.shared, delegate = AppDelegate()
            app.delegate = delegate
            withExtendedLifetime(delegate) { app.run() }
        }
    }
}
@MainActor final class Nav: ObservableObject { static let shared = Nav(); @Published var tab = 0 }

@MainActor final class AppDelegate: NSObject, NSApplicationDelegate, NSWindowDelegate {
    private var window: NSWindow?
    func applicationDidFinishLaunching(_ n: Notification) {
        buildMenu()
        let e = NSAppleEventManager.shared().currentAppleEvent
        let atLogin = e?.eventID == AEEventID(kAEOpenApplication) && e?.paramDescriptor(forKeyword: AEKeyword(keyAEPropData))?.enumCodeValue == OSType(keyAELaunchedAsLogInItem)
        let a = CommandLine.arguments
        if let i = a.firstIndex(of: "--tab"), i + 1 < a.count { Nav.shared.tab = Int(a[i + 1]) ?? 0 }
        Bar.all.forEach { $0.apply() }
        if !(inBar && (atLogin || CommandLine.arguments.contains("--bar"))) { showWindow() }
    }
    func applicationShouldTerminateAfterLastWindowClosed(_ a: NSApplication) -> Bool { !inBar }
    func applicationShouldHandleReopen(_ a: NSApplication, hasVisibleWindows v: Bool) -> Bool { showWindow(); return false }
    func windowWillClose(_ n: Notification) { window?.contentViewController = nil; window = nil; updatePolicy() }
    private var inBar: Bool { Bar.all.contains(where: \.active) }
    /// With only the menu bar showing there is no Dock icon.
    func updatePolicy() { NSApp.setActivationPolicy(window != nil || !inBar ? .regular : .accessory) }
    @objc func showWindow() {
        if window == nil {
            let w = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 720, height: 660), styleMask: [.titled, .closable, .miniaturizable, .resizable], backing: .buffered, defer: false)
            w.title = "XeGfx Setup"; w.isReleasedWhenClosed = false; w.delegate = self
            w.contentViewController = NSHostingController(rootView: MainView()); w.setContentSize(NSSize(width: 720, height: 660)); w.center(); window = w
        }
        updatePolicy(); window?.makeKeyAndOrderFront(nil); NSApp.activate(ignoringOtherApps: true)
    }
    @objc func showBarSettings() { Nav.shared.tab = 2; showWindow() }
    @objc func showMux() { Nav.shared.tab = 5; showWindow() }
    func buildMenu() {
        let main = NSMenu()
        func add(_ t: String, _ items: [(String, Selector, String)]) {
            let h = NSMenuItem(), m = NSMenu(title: t); items.forEach { m.addItem(withTitle: $0.0, action: $0.1, keyEquivalent: $0.2) }; h.submenu = m; main.addItem(h) }
        add("XeGfx Setup", [(L("Sair do XeGfx Setup", "Quit XeGfx Setup"), #selector(NSApplication.terminate(_:)), "q")])
        add(L("Editar", "Edit"), [(L("Copiar", "Copy"), #selector(NSText.copy(_:)), "c"), (L("Selecionar tudo", "Select All"), #selector(NSText.selectAll(_:)), "a")])
        add(L("Janela", "Window"), [(L("Minimizar", "Minimize"), #selector(NSWindow.performMiniaturize(_:)), "m"), (L("Fechar", "Close"), #selector(NSWindow.performClose(_:)), "w")])
        NSApp.mainMenu = main
    }
}

extension Status {
    var icon: String { switch self { case .ok: "checkmark.circle.fill"; case .info: "info.circle.fill"; case .warning: "exclamationmark.triangle.fill"; case .failure: "xmark.octagon.fill" } }
    var color: Color { switch self { case .ok: .green; case .info: .secondary; case .warning: .orange; case .failure: .red } }
}
extension Level {
    var label: String { switch self { case .recommended: L("Recomendado", "Recommended"); case .reported: L("Há relato de uso", "Reported working"); case .experimental: L("Experimental", "Experimental")
        case .caution: L("Com cuidado", "Caution"); case .unsupported: L("Não serve aqui", "Not for this Mac") } }
    var color: Color { switch self { case .recommended: .green; case .reported: .blue; case .experimental: .orange; case .caution: .red; case .unsupported: .secondary } }
}

struct MainView: View {
    @State private var d: Diagnosis?
    @State private var report = ""
    @State private var message = Loc("")
    @State private var preview = false
    @ObservedObject private var nav = Nav.shared
    @ObservedObject private var prefs = BarPrefs.shared
    private let hasMux = muxLaptop(Feed.shared.machine)

    var body: some View {
        VStack(spacing: 0) {
            if let d {
                HStack(spacing: 12) {
                    Picker("", selection: $nav.tab) { Text(L("Este Mac", "This Mac")).tag(0); Text(L("Instalar", "Install")).tag(3); Text("Monitor").tag(1); Text(L("Barra de menus", "Menu bar")).tag(2); if hasMux { Text("Mux Switch").tag(5) }; Text(L("Créditos", "Credits")).tag(4) }
                        .pickerStyle(.segmented).labelsHidden().frame(maxWidth: hasMux ? 520 : 430)
                    Spacer(minLength: 0)
                    Picker("", selection: $prefs.language) { Text("English").tag("en"); Text("Português").tag("pt") }.labelsHidden().frame(width: 112).accessibilityLabel("Language")
                }.padding(.horizontal, 12).padding(.vertical, 10)
                switch nav.tab { case 1: MonitorView().id(prefs.language); case 2: BarSettings(); case 3: InstallView(d: d); case 4: CreditsView().id(prefs.language); case 5: MuxView(); default: ScrollView { content(d).padding(20) } }
            } else {
                VStack(spacing: 12) { ProgressView(); Text(L("Conferindo este Mac…", "Checking this Mac…")).foregroundStyle(.secondary) }.frame(maxWidth: .infinity, maxHeight: .infinity) }
            Divider()
            HStack {
                Button(L("Conferir de novo", "Check again"), action: start).disabled(d == nil)
                Text(message.shown).font(.callout).foregroundStyle(.secondary).lineLimit(1)
                Spacer()
                Button(L("Mostrar arquivos", "Show files")) { NSWorkspace.shared.open(supportFolder) }.disabled(d == nil)
                Button(L("Enviar relatório…", "Send report…")) { preview = true }.keyboardShortcut(.defaultAction).disabled(d == nil)
            }.padding(12)
        }
        .frame(minWidth: 660, minHeight: 620)
        .onAppear(perform: start)
        .sheet(isPresented: $preview) { sheet }
    }

    @ViewBuilder private func content(_ d: Diagnosis) -> some View {
        VStack(alignment: .leading, spacing: 18) {
            HStack(spacing: 10) {
                Image(systemName: (d.passed ? Status.ok : .failure).icon).font(.largeTitle).foregroundStyle((d.passed ? Status.ok : .failure).color)
                VStack(alignment: .leading) {
                    Text(d.passed ? L("Diagnóstico aprovado", "Diagnosis passed") : L("O diagnóstico achou problemas", "The diagnosis found problems")).font(.title2.bold())
                    Text(L("Conferir só lê: nada foi alterado.", "Checking only reads: nothing was changed.")).foregroundStyle(.secondary)
                }
            }
            GroupBox(L("Este Mac", "This Mac")) {
                Grid(alignment: .leading, horizontalSpacing: 14, verticalSpacing: 6) {
                    row(L("Modelo (SMBIOS)", "Model (SMBIOS)"), "\(modelName(d.machine.smbios)) · \(d.machine.smbios)")
                    row(L("Processador", "CPU"), d.machine.cpu.name + (d.machine.cpu.generation.isEmpty ? "" : " · \(d.machine.cpu.generation)"))
                    row(L("Núcleos", "Cores"), L("\(d.machine.cpu.physicalCores) núcleos, \(d.machine.cpu.logicalCores) threads", "\(d.machine.cpu.physicalCores) cores, \(d.machine.cpu.logicalCores) threads") + (d.machine.cpu.hybrid ? L(" · tipos P e E", " · P and E types") : ""))
                    ForEach(Array(d.machine.gpus.enumerated()), id: \.offset) { _, g in row("GPU", "\(g.vendor):\(g.id) · \(g.family)" + (g.integrated ? L(" · integrada", " · integrated") : "")) }
                    row("macOS", "\(d.machine.macOS) (\(d.machine.build))")
                    row("OpenCore", d.machine.openCore ?? "?")
                }.padding(6).frame(maxWidth: .infinity, alignment: .leading)
            }
            GroupBox(L("O que serve a este Mac", "What suits this Mac")) {
                VStack(alignment: .leading, spacing: 10) {
                    ForEach(d.modules) { m in
                        HStack(alignment: .firstTextBaseline) {
                            VStack(alignment: .leading) { Text(m.name).bold() + Text(m.installed ? L("  instalado", "  installed") : "").foregroundColor(.secondary); Text(m.reason.shown).font(.callout).foregroundStyle(.secondary) }
                            Spacer()
                            Text(m.level.label).font(.callout.bold()).foregroundStyle(m.level.color)
                        }
                    }
                }.padding(6)
            }
            GroupBox(L("Diagnóstico", "Diagnosis")) {
                VStack(alignment: .leading, spacing: 8) {
                    ForEach(d.checks) { c in
                        HStack(alignment: .firstTextBaseline) {
                            Image(systemName: c.status.icon).foregroundStyle(c.status.color).frame(width: 20)
                            Text(c.title.shown).frame(width: 190, alignment: .leading)
                            Text(c.detail.shown).foregroundStyle(.secondary).textSelection(.enabled).frame(maxWidth: .infinity, alignment: .leading)
                        }.accessibilityElement(children: .combine)
                    }
                }.padding(6)
            }
            GroupBox(L("Boot-args em uso", "Boot arguments in use")) {
                Grid(alignment: .leading, horizontalSpacing: 14, verticalSpacing: 4) {
                    ForEach(Array(currentArgs().enumerated()), id: \.offset) { _, a in
                        GridRow { Text(a).font(.system(.callout, design: .monospaced)).lineLimit(1).truncationMode(.middle).frame(maxWidth: 300, alignment: .leading); Text(argText(a)?.shown ?? "").font(.callout).foregroundStyle(.secondary) } }
                }.padding(6).frame(maxWidth: .infinity, alignment: .leading).textSelection(.enabled)
            }
        }
    }
    private func row(_ k: String, _ v: String) -> some View { GridRow { Text(k).foregroundStyle(.secondary); Text(v).textSelection(.enabled) } }

    private var sheet: some View {
        VStack(alignment: .leading, spacing: 12) {
            Text(L("Isto é tudo o que vai no relatório", "This is everything in the report")).font(.title3.bold())
            Text(L("O texto será copiado e a página do GitHub vai abrir. Cole no último campo, leia e publique você mesmo. O relatório fica público.",
                   "The text is copied and the GitHub page opens. Paste it into the last field, read it and publish it yourself. The report will be public.")).foregroundStyle(.secondary)
            ScrollView { Text(report).font(.system(size: 11, design: .monospaced)).textSelection(.enabled).frame(maxWidth: .infinity, alignment: .leading).padding(8) }
                .background(Color(nsColor: .textBackgroundColor)).border(.separator)
            HStack { Spacer(); Button(L("Cancelar", "Cancel")) { preview = false }.keyboardShortcut(.cancelAction)
                Button(L("Copiar e abrir o GitHub", "Copy and open GitHub")) { if let d { openIssue(d, report: report) }; preview = false }.keyboardShortcut(.defaultAction) }
        }.padding(20).frame(width: 760, height: 560)
    }
    private func start() {
        d = nil; message = Loc("")
        DispatchQueue.global(qos: .userInitiated).async {
            let r = diagnose(), t = reportText(r), saved = try? save(r, report: t)
            DispatchQueue.main.async { d = r; report = t
                message = saved.map { Loc("Salvo: ", "Saved: ") + Loc($0.map(\.lastPathComponent).joined(separator: ", ")) } ?? Loc("Não consegui salvar os arquivos", "Could not save the files") }
        }
    }
}

/// --bar-image <file.png>: the condensed bar with every item, twice the size, to check the drawing without touching the menu bar.
@MainActor func barPicture(_ path: String) {
    let s = Sampler(readGPUs()); _ = s.read(); sleep(1); let r = s.read()
    let img = barImage((CommandLine.arguments.contains("--rtx") ? Bar.rtx : .shared).items.map { ($0, barValue($0.id, r)) }, colored: BarPrefs.shared.colored, linear: false)
    guard let b = NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: Int(img.size.width * 4), pixelsHigh: Int(img.size.height * 4), bitsPerSample: 8, samplesPerPixel: 4,
                                   hasAlpha: true, isPlanar: false, colorSpaceName: .deviceRGB, bytesPerRow: 0, bitsPerPixel: 0) else { return }
    b.size = img.size
    NSGraphicsContext.current = NSGraphicsContext(bitmapImageRep: b)
    NSColor(red: 0.16, green: 0.48, blue: 0.70, alpha: 1).setFill(); NSRect(origin: .zero, size: img.size).fill()
    NSAppearance(named: .darkAqua)?.performAsCurrentDrawingAppearance { img.draw(in: NSRect(origin: .zero, size: img.size)) }
    try? b.representation(using: .png, properties: [:])?.write(to: URL(fileURLWithPath: path))
}
