import SwiftUI
import Combine
import ServiceManagement

// MARK: one source of readings for the window, the panel and the menu bar

@MainActor final class Feed: ObservableObject {
    static let shared = Feed()
    @Published private(set) var reading = Reading()
    @Published private(set) var history: [String: [Double]] = [:]
    let machine: Machine
    private let sampler: Sampler
    private var viewers = 0, timer: Timer?, asleep = false
    private init() {
        machine = readMachine(); sampler = Sampler(machine.gpus); _ = sampler.read()
        let c = NSWorkspace.shared.notificationCenter
        c.addObserver(forName: NSWorkspace.screensDidSleepNotification, object: nil, queue: .main) { _ in MainActor.assumeIsolated { Feed.shared.asleep = true; Feed.shared.schedule() } }
        c.addObserver(forName: NSWorkspace.screensDidWakeNotification, object: nil, queue: .main) { _ in MainActor.assumeIsolated { Feed.shared.asleep = false; Feed.shared.schedule() } }
    }
    func open() { viewers += 1; schedule() }
    func close() { viewers = max(0, viewers - 1); schedule() }
    /// 2 s while someone looks at the monitor, the chosen interval for the menu bar alone, nothing otherwise.
    func schedule() {
        timer?.invalidate(); timer = nil
        let on = Bar.all.filter(\.active)
        guard !asleep, viewers > 0 || !on.isEmpty else { return }
        let every = viewers > 0 ? 2.0 : Double(on.map(\.p.every).min() ?? 5)
        let t = Timer(timeInterval: every, repeats: true) { _ in MainActor.assumeIsolated { Feed.shared.tick() } }
        t.tolerance = every / 5; RunLoop.main.add(t, forMode: .common); timer = t
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.6) { MainActor.assumeIsolated { Feed.shared.tick() } }
    }
    private func tick() {
        guard timer != nil else { return }
        let r = sampler.read(); reading = r
        func put(_ k: String, _ v: Double?) { if let v { history[k] = ((history[k] ?? []) + [v]).suffix(60) } }
        put("cpu", r.cpu); put("ram", r.ramPercent); r.gpus.forEach { put($0.id, $0.use); put($0.id + ".clock", $0.clock) }
    }
}

// MARK: what can be shown

struct BarItem: Identifiable, Equatable { var id: String, label: String, title: String, widest: String, color: NSColor }

@MainActor func barItems(_ m: Machine) -> [BarItem] {
    var o = [BarItem(id: "cpu.use", label: "CPU", title: L("Processador: uso", "CPU: usage"), widest: "100%", color: .systemBlue),
             BarItem(id: "cpu.temp", label: "CPU", title: L("Processador: temperatura", "CPU: temperature"), widest: "100°", color: .systemBlue)]
    var extra = 0
    for g in m.gpus {
        if !g.integrated { extra += 1 }
        let l = g.integrated ? "iGPU" : extra > 1 ? "GPU\(extra)" : "GPU", n = g.vendor == "8086" ? "Intel" : g.vendor == "10de" ? "NVIDIA" : g.vendor == "1002" ? "AMD" : g.vendor
        let c: NSColor = g.vendor == "8086" ? .systemTeal : g.vendor == "10de" ? .systemGreen : .systemRed, k = g.vendor + g.id
        o.append(BarItem(id: k + ".use", label: l, title: "GPU \(n): " + L("uso", "usage"), widest: "100%", color: c))
        if g.vendor == "8086" { o.append(BarItem(id: k + ".mhz", label: l, title: "GPU \(n): clock", widest: "2000M", color: c)) }
        else { o.append(BarItem(id: k + ".temp", label: l, title: "GPU \(n): " + L("temperatura", "temperature"), widest: "100°", color: c)) }
    }
    o.append(BarItem(id: "ram.use", label: "RAM", title: L("Memória RAM: uso", "RAM: usage"), widest: "100%", color: .systemPurple))
    o.append(BarItem(id: "ram.gb", label: "RAM", title: L("Memória RAM: GB em uso", "RAM: GB in use"), widest: "128,8G", color: .systemPurple))
    o.append(BarItem(id: "swap", label: "SWAP", title: L("Swap em uso", "Swap in use"), widest: "88,8G", color: .systemOrange))
    return o
}
/// The NVIDIA GPU of a laptop with a mux, as its own item of the bar: core, memory and video, or GC6 while it is powered down.
@MainActor func rtxItems(_ m: Machine) -> [BarItem] {
    guard let g = m.gpus.first(where: { $0.vendor == "10de" }) else { return [] }
    let id = Int(g.id, radix: 16) ?? 0, gtx = (0x1f80...0x1fff).contains(id) || (0x2180...0x21ff).contains(id), n = gtx ? "GTX" : "RTX"
    return [BarItem(id: "rtx.core", label: n, title: "\(n): " + L("núcleo, uso", "core, usage"), widest: "100%", color: .systemGreen),
            BarItem(id: "rtx.mem", label: "MEM", title: "\(n): " + L("memória, uso", "memory, usage"), widest: "100%", color: .systemPurple),
            BarItem(id: "rtx.video", label: L("VÍD", "VID"), title: "\(n): " + L("vídeo, uso", "video, usage"), widest: "100%", color: .systemOrange)]
}
extension NSColor {
    convenience init?(hex: String) {
        guard hex.count == 7, hex.hasPrefix("#"), let v = UInt32(hex.dropFirst(), radix: 16) else { return nil }
        self.init(srgbRed: CGFloat(v >> 16 & 255) / 255, green: CGFloat(v >> 8 & 255) / 255, blue: CGFloat(v & 255) / 255, alpha: 1)
    }
    var hex: String? {
        guard let c = usingColorSpace(.sRGB) else { return nil }
        func b(_ x: CGFloat) -> Int { Int((min(1, max(0, x)) * 255).rounded()) }
        return String(format: "#%02X%02X%02X", b(c.redComponent), b(c.greenComponent), b(c.blueComponent))
    }
}
func barValue(_ id: String, _ r: Reading) -> String {
    func p(_ v: Double?) -> String { v.map { "\(Int($0.rounded()))%" } ?? "–" }
    func t(_ v: Double?) -> String { v.map { "\(Int($0.rounded()))°" } ?? "–" }
    func g(_ b: UInt64) -> String { String(format: "%.1fG", locale: numberLocale, Double(b) / 1_073_741_824) }
    switch id {
    case "cpu.use": return p(r.cpu)
    case "cpu.temp": return t(r.cpuTemp)
    case "ram.use": return p(r.ramPercent)
    case "ram.gb": return g(r.ramUsed)
    case "swap": return g(r.swap)
    case "rtx.core", "rtx.mem", "rtx.video":
        guard let u = r.gpus.first(where: { $0.id.hasPrefix("10de") }) else { return "–" }
        return u.asleep ? "GC6" : p(id == "rtx.core" ? u.use : id == "rtx.mem" ? u.memory : u.video)
    default:
        guard let u = r.gpus.first(where: { id.hasPrefix($0.id + ".") }) else { return "–" }
        return id.hasSuffix(".use") ? p(u.use) : id.hasSuffix(".temp") ? t(u.temp) : u.mhz.map { "\($0)M" } ?? "–"
    }
}

/// While the GPU is in GC6 the first item says so and the others show nothing, at the same width.
func barCells(_ i: [BarItem], _ r: Reading) -> [(BarItem, String)] {
    let v = i.map { barValue($0.id, r) }, first = v.firstIndex(of: "GC6")
    return zip(i, v).enumerated().map { n, c in (c.0, c.1 == "GC6" && n != first ? "–" : c.1) }
}

/// One set of choices for each group of items: the general one, and the NVIDIA GPU's in the Mux Switch tab.
@MainActor final class BarPrefs: ObservableObject {
    static let shared = BarPrefs("bar", ["cpu.use", "cpu.temp"]), rtx = BarPrefs("rtxBar", ["rtx.core", "rtx.mem", "rtx.video"])
    private let d = UserDefaults.standard, key: String
    @Published var on: Bool { didSet { d.set(on, forKey: key + "On"); changed() } }
    @Published var linear: Bool { didSet { d.set(linear, forKey: key + "Linear"); changed() } }
    @Published var colored: Bool { didSet { d.set(colored, forKey: key + "Colored"); changed() } }
    /// Item id to "#RRGGBB"; an item that is not here has its original colour.
    @Published var colors: [String: String] { didSet { d.set(colors, forKey: key + "Colors"); DispatchQueue.main.async { MainActor.assumeIsolated { self.bar.recolor() } } } }
    @Published var every: Int { didSet { d.set(every, forKey: key + "Every"); changed() } }
    @Published var language: String { didSet { d.set(language, forKey: "language"); DispatchQueue.main.async { MainActor.assumeIsolated { Bar.all.forEach { $0.apply() } } }; (NSApp.delegate as? AppDelegate)?.buildMenu() } }
    @Published var items: [String] { didSet { d.set(items, forKey: key + "Items"); changed() } }
    private var bar: Bar { self === BarPrefs.rtx ? .rtx : .shared }
    private init(_ k: String, _ first: [String]) {
        key = k; d.register(defaults: [k + "Every": 5, k + "Colored": false, k + "Items": first])
        language = d.string(forKey: "language") == "pt" ? "pt" : "en"
        on = d.bool(forKey: k + "On"); linear = d.bool(forKey: k + "Linear"); colored = d.bool(forKey: k + "Colored")
        colors = d.dictionary(forKey: k + "Colors") as? [String: String] ?? [:]
        every = max(1, d.integer(forKey: k + "Every")); items = d.stringArray(forKey: k + "Items") ?? []
    }
    private func changed() { DispatchQueue.main.async { MainActor.assumeIsolated { self.bar.apply() } } }
}

// MARK: drawing

/// Two rows of label and value, like G15.app: names end and values begin at the same line, so each pair stays together.
/// Each column has room for two digits, the usual case, so the bar rarely moves.
/// The colours are resolved while drawing, so the text follows the menu bar's light or dark look.
func barImage(_ cells: [(BarItem, String)], colored: Bool, linear: Bool) -> NSImage {
    if linear, let c = cells.first { return linearImage(c.0, c.1, colored: colored) }
    let lf = NSFont.systemFont(ofSize: 9, weight: .bold), vf = NSFont.monospacedDigitSystemFont(ofSize: 10, weight: .semibold)
    func w(_ s: String, _ f: NSFont) -> CGFloat { ceil((s as NSString).size(withAttributes: [.font: f]).width) }
    let cols = stride(from: 0, to: cells.count, by: 2).map { Array(cells[$0..<min($0 + 2, cells.count)]) }
    let sizes = cols.map { c in (c.map { w($0.0.label, lf) }.max() ?? 0, c.map { max(w(String($0.0.widest.dropFirst()), vf), w($0.1, vf)) }.max() ?? 0) }
    let gap: CGFloat = 3, sep: CGFloat = 8
    let width = sizes.reduce(0) { $0 + $1.0 + gap + $1.1 } + sep * CGFloat(max(0, cols.count - 1))
    return NSImage(size: NSSize(width: max(1, width), height: 22), flipped: false) { _ in
        var x: CGFloat = 0
        for (c, s) in zip(cols, sizes) {
            for (i, cell) in c.enumerated() {
                let y: CGFloat = c.count == 1 ? 5.5 : i == 0 ? 11 : 0.5
                (cell.0.label as NSString).draw(at: NSPoint(x: x + s.0 - w(cell.0.label, lf), y: y + 0.5), withAttributes: [.font: lf, .foregroundColor: colored ? cell.0.color : NSColor.labelColor])
                (cell.1 as NSString).draw(at: NSPoint(x: x + s.0 + gap, y: y), withAttributes: [.font: vf, .foregroundColor: NSColor.labelColor])
            }
            x += s.0 + gap + s.1 + sep
        }
        return true
    }
}

/// One item at the size of the bar's own text, the value right after its name and as wide as its text.
func linearImage(_ i: BarItem, _ v: String, colored: Bool) -> NSImage {
    let lf = NSFont.systemFont(ofSize: 12, weight: .semibold), vf = NSFont.monospacedDigitSystemFont(ofSize: 13, weight: .medium)
    func w(_ s: String, _ f: NSFont) -> CGFloat { ceil((s as NSString).size(withAttributes: [.font: f]).width) }
    let lw = w(i.label, lf), gap: CGFloat = 4, vw = w(v, vf)
    return NSImage(size: NSSize(width: lw + gap + vw, height: 22), flipped: false) { _ in
        // both on the same baseline
        (i.label as NSString).draw(at: NSPoint(x: 0, y: 6 + lf.descender), withAttributes: [.font: lf, .foregroundColor: colored ? i.color : NSColor.labelColor])
        (v as NSString).draw(at: NSPoint(x: lw + gap, y: 6 + vf.descender), withAttributes: [.font: vf, .foregroundColor: NSColor.labelColor])
        return true
    }
}

/// The picture of a linear item. macOS keeps 16 points between separate items and cuts a button's own image there; a view over
/// the button may reach into them, so half of that space is used. Clicks go to the button.
final class BarPicture: NSImageView {
    static let reach: CGFloat = 4
    override func hitTest(_ p: NSPoint) -> NSView? { nil }
    override func isAccessibilityElement() -> Bool { false }
}

// MARK: the menu bar

@MainActor final class Bar: NSObject, NSPopoverDelegate {
    static let shared = Bar(.shared), rtx = Bar(.rtx), all = [shared, rtx]
    let p: BarPrefs
    private init(_ p: BarPrefs) { self.p = p }
    /// The NVIDIA GPU's own item is only for who uses the mux.
    var active: Bool { p.on && (p === BarPrefs.shared || readMux() != nil) }
    var items: [BarItem] {
        var o = p === BarPrefs.shared ? barItems(Feed.shared.machine) : rtxItems(Feed.shared.machine)
        for i in o.indices { if let h = p.colors[o[i].id], let c = NSColor(hex: h) { o[i].color = c } }
        return o
    }
    private var shown: [(item: NSStatusItem, cells: [BarItem], last: String)] = []
    private var popover: NSPopover?, sub: AnyCancellable?

    func apply() {
        popover?.close()
        shown.forEach { NSStatusBar.system.removeStatusItem($0.item) }; shown = []
        sub = nil
        if active {
            let name = p === BarPrefs.shared ? "bar" : "rtx"
            let all = items.filter { p.items.contains($0.id) }
            // macOS puts each new item to the left, so the linear mode is created backwards to keep the order of the list
            let groups = all.isEmpty ? [[]] : p.linear ? all.reversed().map { [$0] } : [all]
            for g in groups {
                let s = NSStatusBar.system.statusItem(withLength: NSStatusItem.variableLength)
                s.autosaveName = p.linear ? name + "-" + (g.first?.id ?? "none") : name
                s.button?.target = self; s.button?.action = #selector(clicked(_:)); s.button?.sendAction(on: [.leftMouseUp, .rightMouseUp])
                if g.isEmpty { s.button?.image = NSImage(systemSymbolName: "gauge.with.dots.needle.50percent", accessibilityDescription: "XeGfx Setup") }
                shown.append((s, g, ""))
            }
            sub = Feed.shared.$reading.sink { [weak self] r in self?.draw(r) }
        }
        Feed.shared.schedule()
        (NSApp.delegate as? AppDelegate)?.updatePolicy()
    }
    /// The colour panel sends many values while the mouse moves, so the items are only drawn again, not made again.
    func recolor() {
        let all = items
        for i in shown.indices { shown[i].cells = shown[i].cells.map { c in all.first { $0.id == c.id } ?? c }; shown[i].last = "" }
        draw(Feed.shared.reading)
    }
    private func draw(_ r: Reading) {
        var cells: [[(BarItem, String)]] = [], left = barCells(shown.reversed().flatMap(\.cells), r)
        if p.linear { cells = shown.map { $0.cells.isEmpty ? [] : [left.removeLast()] } } else { cells = [left] }
        for i in shown.indices where !shown[i].cells.isEmpty {
            let c = cells[i], key = c.map(\.1).joined(separator: "|")
            if key == shown[i].last { continue }   // the same text is not drawn again: less work for WindowServer
            shown[i].last = key
            let b = shown[i].item.button; let m = barImage(c, colored: p.colored, linear: p.linear)
            if p.linear, let b {
                let v = b.subviews.compactMap { $0 as? BarPicture }.first ?? { let n = BarPicture(); n.imageScaling = .scaleNone; b.clipsToBounds = false; b.addSubview(n); return n }()
                shown[i].item.length = m.size.width - 2 * BarPicture.reach
                v.image = m; v.frame = NSRect(x: -BarPicture.reach, y: 0, width: m.size.width, height: 22)
            } else { b?.image = m }
            let spoken = c.map { "\($0.0.title) \($0.1)" }.joined(separator: ", ")
            b?.toolTip = spoken; b?.setAccessibilityLabel(spoken)
        }
    }
    @objc private func clicked(_ b: NSStatusBarButton) {
        if NSApp.currentEvent?.type == .rightMouseUp || NSApp.currentEvent?.modifierFlags.contains(.control) == true {
            let m = NSMenu()
            for (t, a) in [(L("Abrir o XeGfx Setup", "Open XeGfx Setup"), #selector(AppDelegate.showWindow)), (p === BarPrefs.shared ? L("Escolher o que aparece…", "Choose what is shown…") : "Mux Switch…", p === BarPrefs.shared ? #selector(AppDelegate.showBarSettings) : #selector(AppDelegate.showMux))] {
                let i = NSMenuItem(title: t, action: a, keyEquivalent: ""); i.target = NSApp.delegate; m.addItem(i) }
            m.addItem(.separator()); m.addItem(NSMenuItem(title: L("Sair", "Quit"), action: #selector(NSApplication.terminate(_:)), keyEquivalent: ""))
            m.popUp(positioning: nil, at: NSPoint(x: 0, y: b.bounds.height + 4), in: b); return
        }
        if let p = popover, p.isShown { p.close(); return }
        let p = NSPopover(); p.behavior = .transient; p.delegate = self
        if self.p === BarPrefs.rtx {   // the NVIDIA item opens the mux and nothing else
            let mux = MuxSwitch.shared; mux.forget()
            let h = NSHostingController(rootView: MuxCard(small: true).padding(16).frame(width: 430).fixedSize(horizontal: false, vertical: true).onAppear { mux.open() }.onDisappear { mux.close() })
            h.sizingOptions = .preferredContentSize; p.contentViewController = h
        } else {
            let h = NSHostingController(rootView: MonitorView(compact: true).frame(width: 430, height: 520)); h.view.frame.size = NSSize(width: 430, height: 520)
            p.contentViewController = h; p.contentSize = NSSize(width: 430, height: 520) }
        p.show(relativeTo: b.bounds, of: b, preferredEdge: .minY); NSApp.activate(ignoringOtherApps: true); popover = p
    }
    func popoverDidClose(_ n: Notification) { popover?.contentViewController = nil; popover = nil }
}

// MARK: the settings tab

/// The macOS colour panel, for the item whose dot was clicked.
@MainActor final class ColorChoice: NSObject {
    static let shared = ColorChoice()
    private var id: String?, prefs = BarPrefs.shared
    func open(_ i: BarItem, _ p: BarPrefs) {
        prefs = p
        let c = NSColorPanel.shared
        c.setTarget(nil); c.setAction(nil)   // setting the starting colour must not count as a choice
        c.showsAlpha = false; c.isContinuous = true; c.color = i.color.usingColorSpace(.sRGB) ?? i.color; c.title = i.title
        id = i.id; c.setTarget(self); c.setAction(#selector(picked(_:))); c.makeKeyAndOrderFront(nil)
    }
    func close() {
        id = nil
        guard NSColorPanel.sharedColorPanelExists else { return }
        NSColorPanel.shared.setTarget(nil); NSColorPanel.shared.setAction(nil); NSColorPanel.shared.close()
    }
    @objc private func picked(_ c: NSColorPanel) { if let id, let h = c.color.hex { prefs.colors[id] = h } }
}

/// The choices of one group of items, the same in the two tabs.
struct BarOptions: View {
    let title: String, bar: Bar
    @ObservedObject var p: BarPrefs
    @ObservedObject var feed = Feed.shared
    init(_ title: String, _ bar: Bar) { self.title = title; self.bar = bar; p = bar.p }

    var body: some View {
        let all = bar.items, chosen = barCells(all.filter { p.items.contains($0.id) }, feed.reading)
            VStack(alignment: .leading, spacing: 16) {
                Toggle(title, isOn: $p.on).toggleStyle(.switch).font(.title3.bold())
                GroupBox(L("Prévia", "Preview")) {
                    HStack(spacing: 16) {
                        if chosen.isEmpty { Text(L("Escolha pelo menos um item.", "Choose at least one item.")).foregroundStyle(.secondary) }
                        ForEach(p.linear ? chosen.map { [$0] } : chosen.isEmpty ? [] : [chosen], id: \.first?.0.id) { g in
                            Image(nsImage: barImage(g, colored: p.colored, linear: p.linear)) }
                        Spacer()
                    }.padding(8).frame(minHeight: 34)
                }
                GroupBox(L("Como mostrar", "Layout")) {
                    VStack(alignment: .leading, spacing: 10) {
                        Picker("", selection: $p.linear) {
                            Text(L("Condensado: tudo junto, em duas linhas", "Condensed: all together, in two rows")).tag(false)
                            Text(L("Linear: cada item separado na barra", "Linear: each item on its own in the bar")).tag(true)
                        }.pickerStyle(.radioGroup).labelsHidden()
                        HStack {
                            Toggle(L("Nomes coloridos", "Coloured names"), isOn: $p.colored)
                            if p.colored {
                                Text(L("clique na bolinha de cada item", "click the dot of each item")).font(.callout).foregroundStyle(.secondary)
                                Spacer()
                                Button(L("Cores originais", "Original colours")) { ColorChoice.shared.close(); p.colors = [:] }.disabled(p.colors.isEmpty)
                            }
                        }
                        Picker(L("Atualizar a cada", "Update every"), selection: $p.every) { ForEach([2, 5, 10], id: \.self) { Text("\($0) s").tag($0) } }.frame(width: 220)
                    }.padding(6).frame(maxWidth: .infinity, alignment: .leading)
                }
                GroupBox(L("O que mostrar", "What to show")) {
                    LazyVGrid(columns: [GridItem(.flexible(), alignment: .leading), GridItem(.flexible(), alignment: .leading)], alignment: .leading, spacing: 8) {
                        ForEach(all) { i in
                            HStack(spacing: 8) {
                            if p.colored {
                                Button { ColorChoice.shared.open(i, p) } label: {
                                    Circle().fill(Color(nsColor: i.color)).overlay(Circle().strokeBorder(.primary.opacity(0.25), lineWidth: 1)).frame(width: 14, height: 14).contentShape(Circle())
                                }.buttonStyle(.plain).help(L("Escolher a cor", "Choose the colour")).accessibilityLabel(L("Cor: ", "Colour: ") + i.title)
                            }
                            Toggle(isOn: Binding(get: { p.items.contains(i.id) }, set: { v in p.items = all.map(\.id).filter { $0 == i.id ? v : p.items.contains($0) } })) {
                                Text(i.title) + Text("  " + barValue(i.id, feed.reading)).foregroundColor(.secondary) }
                            }
                        }
                    }.padding(6)
                }
            }.onAppear { feed.open() }.onDisappear { feed.close(); ColorChoice.shared.close() }
            .onChange(of: p.colored) { v in if !v { ColorChoice.shared.close() } }
    }
}

struct BarSettings: View {
    @ObservedObject private var p = BarPrefs.shared
    @ObservedObject private var rtx = BarPrefs.rtx
    @State private var login = SMAppService.mainApp.status == .enabled
    @State private var note = ""

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 16) {
                BarOptions(L("Mostrar na barra de menus", "Show in the menu bar"), .shared)
                VStack(alignment: .leading, spacing: 4) {
                    Toggle(L("Abrir no login, só na barra", "Open at login, in the bar only"), isOn: Binding(get: { login }, set: setLogin)).disabled(!p.on && !Bar.rtx.active)
                    if !note.isEmpty { Text(note).font(.callout).foregroundStyle(.orange) }
                }
            }.padding(20)
        }
    }
    private func setLogin(_ v: Bool) {
        note = ""
        if v && !Bundle.main.bundlePath.contains("/Applications/") { note = L("Mova o app para a pasta Aplicativos antes.", "Move the app to the Applications folder first."); return }
        do { if v { try SMAppService.mainApp.register() } else { try SMAppService.mainApp.unregister() } } catch { note = error.localizedDescription }
        login = SMAppService.mainApp.status == .enabled
        if v && SMAppService.mainApp.status == .requiresApproval { note = L("Autorize em Ajustes > Geral > Itens de Início.", "Allow it in Settings > General > Login Items.") }
    }
}
