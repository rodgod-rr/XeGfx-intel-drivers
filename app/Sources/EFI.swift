import Foundation
import CryptoKit
import DiskArbitration

/// Changes to an OpenCore EFI on a USB stick or in a folder. Three rules: the internal disk's EFI partition is refused, nothing is written
/// that was not listed first, and the original config.plist stays beside the new one for undo.
/// What is changed for XeGfx follows docs/INSTALL.md of the XeGfx repository.

struct EFIOptions { var video = false, cores = false, nvidiaOff = false, nvidiaPath: String?, args: [String] = [], remove: Set<String> = [], kexts: [Dropped] = [], rescue = false, anchor = false, amfi = AMFIStep.notYet }
struct EFIError: Error { let text: Loc; init(_ p: String, _ e: String) { text = Loc(p, e) } }
struct EFIPlan { var config: Data, changes: [Loc], copyCores: Bool, args: [String], kexts: [Dropped] = [], copyRescue = false }   // kexts: the folders to copy

private let appleGUID = "7C436110-AB2A-4BBB-A880-FE41995C9F82", iGPUPath = "PciRoot(0x0)/Pci(0x2,0x0)"
private let otherGPUKexts: Set = ["WhateverGreen.kext", "WhateverXe.kext", "NootedBlue.kext", "NootedGreen.kext", "XeGuC.kext", "XeGuCFirmware.kext"]
private let otherGPUArgs = ["wex", "-wex", "igfx", "-igfx", "xeguc", "-xeguc", "-weg", "weg", "agdpmod=", "gfxrst="]
let coresKext = "IntelHybridCores.kext", rescueTool = "XeGfxRescue.efi"

/// Extra options a person can turn on, all from the two projects' own documentation.
struct BootOption: Identifiable { var id: String, text: Loc, cores: Bool }
let bootOptions = [
    BootOption(id: "-xeintelfbnomodes", text: Loc("Só a resolução e a taxa do firmware", "Only the firmware's resolution and refresh rate"), cores: false),
    BootOption(id: "xeintelfbhidpi=1", text: Loc("Modos HiDPI maiores que o painel (experimental)", "HiDPI modes larger than the panel (experimental)"), cores: false),
    BootOption(id: "-xeintelfbnobl", text: Loc("Sem controle de brilho", "No brightness control"), cores: false),
    BootOption(id: "xegfxvideo=0", text: Loc("Sem vídeo por hardware da Intel", "No Intel hardware video"), cores: false),
    BootOption(id: "hcmode=4", text: Loc("Tarefas de fundo só nos núcleos E", "Background work only on E-cores"), cores: true),
    BootOption(id: "-hctput", text: Loc("Prioriza rendimento: núcleos E antes do HyperThreading", "Throughput: E-cores before HyperThreading"), cores: true),
]

func forOtherGPUDriver(_ a: String) -> Bool { otherGPUArgs.contains { a.hasPrefix($0) } }
/// Adds an argument; "name=value" takes the place of the same name with another value.
func setArg(_ list: [String], _ a: String) -> [String] {
    let name = a.split(separator: "=", maxSplits: 1).first.map(String.init) ?? a
    return a.contains("=") ? list.filter { !$0.hasPrefix(name + "=") } + [a] : list.contains(a) ? list : list + [a]
}

/// `present`: the bundles already in OC/Kexts, by path. `ours`: the version of IntelHybridCores inside the app; an older one there is replaced.
func planEFI(_ data: Data, _ o: EFIOptions, coresPresent: Bool, present: [String: Bundle1] = [:], rescuePresent: Bool = false, ours: String? = nil) throws -> EFIPlan {
    guard let root = try? PropertyListSerialization.propertyList(from: data, options: .mutableContainersAndLeaves, format: nil) as? NSMutableDictionary,
          let kernel = root["Kernel"] as? NSMutableDictionary, let add = kernel["Add"] as? NSMutableArray,
          let props = (root["DeviceProperties"] as? NSMutableDictionary)?["Add"] as? NSMutableDictionary,
          let nvram = root["NVRAM"] as? NSMutableDictionary, let nvAdd = (nvram["Add"] as? NSMutableDictionary)?[appleGUID] as? NSMutableDictionary
    else { throw EFIError("Este config.plist não parece ser do OpenCore.", "This config.plist does not look like OpenCore's.") }
    if let v = ((root["Misc"] as? NSDictionary)?["Security"] as? NSDictionary)?["Vault"] as? String, v != "Optional" {
        throw EFIError("Esta EFI usa Vault: mudar o config.plist impediria o boot.", "This EFI uses Vault: changing config.plist would stop it from booting.") }
    var log: [Loc] = [], copy = false
    func bundle(_ e: Any) -> String { ((e as? NSDictionary)?["BundlePath"] as? String ?? "") }
    func enabled(_ e: Any) -> Bool { (e as? NSDictionary)?["Enabled"] as? Bool ?? false }
    func disable(_ e: Any, _ name: String) { (e as? NSMutableDictionary)?["Enabled"] = false; log.append(Loc("Desligar \(name)", "Disable \(name)")) }

    let before = (nvAdd["boot-args"] as? String ?? "").split(separator: " ").map(String.init)
    var args = before.filter { !o.remove.contains($0) }
    let chosen = o.kexts.filter { !(o.video && otherGPUKexts.contains($0.name)) && !(o.cores && $0.name == coresKext) }
    let toCopy = chosen.filter { present[$0.name].map(\.version) != $0.bundles[0].version }
    try addKexts(add, chosen, present, &log)
    for k in toCopy { let v = k.bundles[0].version
        log.append(present[k.name].map { Loc("Trocar o \(k.name) \($0.version) pelo \(v)", "Replace \(k.name) \($0.version) with \(v)") } ?? Loc("Copiar o \(k.name) \(v) para OC/Kexts", "Copy \(k.name) \(v) to OC/Kexts")) }

    if o.video {
        let g = props[iGPUPath] as? NSMutableDictionary ?? NSMutableDictionary()
        if g["device-id"] as? Data != Data([0xFF, 0xFF, 0, 0]) {
            g["device-id"] = Data([0xFF, 0xFF, 0, 0]); log.append(Loc("GPU Intel: device-id = FFFF0000, para o XeGfx assumir", "Intel GPU: device-id = FFFF0000, so that XeGfx takes it")) }
        let old = (g.allKeys as? [String] ?? []).filter { $0 == "AAPL,ig-platform-id" || $0.hasPrefix("framebuffer-") }.sorted()
        if !old.isEmpty { g.removeObjects(forKeys: old); log.append(Loc("GPU Intel: tirar ", "Intel GPU: remove ") + Loc(old.joined(separator: ", "))) }
        props[iGPUPath] = g
        for e in add where enabled(e) && otherGPUKexts.contains(bundle(e).components(separatedBy: "/")[0]) { disable(e, bundle(e)) }
        for e in kernel["Block"] as? NSMutableArray ?? [] where enabled(e) && (e as? NSDictionary)?["Identifier"] as? String == "com.apple.iokit.IONDRVSupport" {
            disable(e, L("o bloqueio do", "the block of") + " IONDRVSupport") }
        args = args.filter { !forOtherGPUDriver($0) }
        for a in ["-xegfxteste", "xegfxboot=1"] { args = setArg(args, a) }
        if o.nvidiaOff {
            for a in ["-nvoff", "nvfb=0", "nvaccel=0"] { args = setArg(args, a) }
            if let p = o.nvidiaPath {
                let n = props[p] as? NSMutableDictionary ?? NSMutableDictionary()
                if n["AAPL,iokit-ignore-ndrv"] as? Data != Data([1, 0, 0, 0]) {
                    n["AAPL,iokit-ignore-ndrv"] = Data([1, 0, 0, 0]); props[p] = n
                    log.append(Loc("NVIDIA (\(p)): AAPL,iokit-ignore-ndrv = 01000000", "NVIDIA (\(p)): AAPL,iokit-ignore-ndrv = 01000000")) }
            }
        }
    }
    if o.cores {
        func index(_ name: String) -> Int? { (0..<add.count).first { bundle(add[$0]) == name } }
        guard let lilu = index("Lilu.kext"), enabled(add[lilu]) else { throw EFIError("O IntelHybridCores precisa do Lilu ligado nesta EFI.", "IntelHybridCores needs Lilu enabled in this EFI.") }
        if let i = index(coresKext) {
            let e = add[i]
            if !enabled(e) { (e as? NSMutableDictionary)?["Enabled"] = true; log.append(Loc("Ligar o ", "Enable ") + Loc(coresKext)) }
            if i < lilu { add.removeObject(at: i); add.insert(e, at: lilu); log.append(Loc("Mover o \(coresKext) para depois do Lilu", "Move \(coresKext) after Lilu")) }
        } else {
            add.insert(NSMutableDictionary(dictionary: ["Arch": "x86_64", "BundlePath": coresKext, "Comment": "github.com/rodgod-rr/IntelHybridCores", "Enabled": true,
                "ExecutablePath": "Contents/MacOS/IntelHybridCores", "MaxKernel": "", "MinKernel": "22.0.0", "PlistPath": "Contents/Info.plist"]), at: lilu + 1)
            log.append(Loc("Acrescentar o \(coresKext) depois do Lilu", "Add \(coresKext) after Lilu"))
        }
        if !coresPresent { copy = true; log.append(Loc("Copiar o \(coresKext) para OC/Kexts", "Copy \(coresKext) to OC/Kexts")) }
        else if let ours, let v = present[coresKext]?.version, v.compare(ours, options: .numeric) == .orderedAscending { copy = true
            log.append(Loc("Trocar o \(coresKext) \(v) pelo \(ours)", "Replace \(coresKext) \(v) with \(ours)")) }
        if !args.contains("ctrsmt=off") { for e in add where enabled(e) && bundle(e) == "CpuTopologyRebuild.kext" { disable(e, "CpuTopologyRebuild.kext") } }
    }
    if o.rescue {
        guard let misc = root["Misc"] as? NSMutableDictionary, let boot = misc["Boot"] as? NSMutableDictionary else { throw EFIError("Este config.plist não parece ser do OpenCore.", "This config.plist does not look like OpenCore's.") }
        let tools = misc["Tools"] as? NSMutableArray ?? NSMutableArray(); misc["Tools"] = tools
        for (arg, name) in [("off", "XeGfx: turn off"), ("on", "XeGfx: turn on again")] where !tools.contains(where: { ($0 as? NSDictionary)?["Path"] as? String == rescueTool && ($0 as? NSDictionary)?["Arguments"] as? String == arg }) {
            tools.add(NSMutableDictionary(dictionary: ["Arguments": arg, "Auxiliary": false, "Comment": "XeGfx Setup", "Enabled": true, "Flavour": "Auto", "FullNvramAccess": false, "Name": name, "Path": rescueTool, "RealPath": false, "TextMode": true]))
            log.append(Loc("Menu do OpenCore: pôr \"\(name)\"", "OpenCore menu: add \"\(name)\""))
        }
        if boot["ShowPicker"] as? Bool != true { boot["ShowPicker"] = true; log.append(Loc("Mostrar o menu do OpenCore", "Show the OpenCore menu")) }
        if !rescuePresent { log.append(Loc("Copiar o \(rescueTool) para OC/Tools", "Copy \(rescueTool) to OC/Tools")) }
    }
    for a in o.args { args = setArg(args, a) }
    let gone = before.filter { !args.contains($0) }, new = args.filter { !before.contains($0) }
    if !gone.isEmpty { log.append(Loc("boot-args: tirar ", "boot-args: remove ") + Loc(gone.joined(separator: " "))) }
    if !new.isEmpty { log.append(Loc("boot-args: pôr ", "boot-args: add ") + Loc(new.joined(separator: " "))) }
    if gone.count + new.count > 0 {
        nvAdd["boot-args"] = args.joined(separator: " ")
        let del = nvram["Delete"] as? NSMutableDictionary ?? NSMutableDictionary(), l = del[appleGUID] as? NSMutableArray ?? NSMutableArray()
        if !l.contains("boot-args") { l.add("boot-args"); del[appleGUID] = l; nvram["Delete"] = del
            log.append(Loc("NVRAM > Delete: pôr boot-args, para os antigos não ficarem", "NVRAM > Delete: add boot-args, so that old ones do not stay")) }
    }
    return EFIPlan(config: try PropertyListSerialization.data(fromPropertyList: root, format: .xml, options: 0), changes: log, copyCores: copy, args: args, kexts: toCopy, copyRescue: o.rescue && !rescuePresent)
}

/// Adds the entries of the chosen kexts. OpenCore loads them from top to bottom, so each one goes after those it needs, and before
/// any kext already there that needs it. A bundle whose identifier is already loaded is left out: two copies would stop the boot.
private func addKexts(_ add: NSMutableArray, _ chosen: [Dropped], _ present: [String: Bundle1], _ log: inout [Loc]) throws {
    func path(_ i: Int) -> String { (add[i] as? NSDictionary)?["BundlePath"] as? String ?? "" }
    func on(_ i: Int) -> Bool { (add[i] as? NSDictionary)?["Enabled"] as? Bool ?? false }
    var known = present; for b in chosen.flatMap(\.bundles) { known[b.path] = b }
    func loaded() -> [String: Int] { var r: [String: Int] = [:]; for i in 0..<add.count where on(i) { if let b = known[path(i)], r[b.id] == nil { r[b.id] = i } }; return r }

    var todo: [Bundle1] = []
    for b in chosen.flatMap(\.bundles) {
        if let i = (0..<add.count).first(where: { path($0) == b.path }) {
            let main = !b.path.contains("/")
            if !on(i), main, loaded()[b.id] == nil { (add[i] as? NSMutableDictionary)?["Enabled"] = true; log.append(Loc("Ligar o \(b.path)", "Enable \(b.path)")) }
        } else if loaded()[b.id] == nil, !todo.contains(where: { $0.id == b.id }) { todo.append(b) }
    }
    while !todo.isEmpty {
        let have = loaded()
        guard let n = todo.firstIndex(where: { $0.needs.allSatisfy { have[$0] != nil } }) else {
            let b = todo[0], miss = b.needs.filter { m in have[m] == nil && !todo.contains { $0.id == m } }
            throw miss.isEmpty ? EFIError("Estas kexts dependem umas das outras em círculo: \(todo.map(\.path).joined(separator: ", "))", "These kexts need each other in a circle: \(todo.map(\.path).joined(separator: ", "))")
                : EFIError("O \(b.path) precisa de \(miss.joined(separator: ", ")), que não está ligado nesta EFI. Ponha essa kext na pasta também.", "\(b.path) needs \(miss.joined(separator: ", ")), which is not enabled in this EFI. Put that kext in the folder too.") }
        let b = todo.remove(at: n), after = b.needs.compactMap { have[$0] }.max() ?? -1
        let before = (0..<add.count).first { i in on(i) && known[path(i)]?.needs.contains(b.id) == true } ?? add.count
        guard after < before else { throw EFIError("A ordem das kexts desta EFI não deixa lugar para o \(b.path).", "The kext order in this EFI leaves no place for \(b.path).") }
        add.insert(NSMutableDictionary(dictionary: ["Arch": "x86_64", "BundlePath": b.path, "Comment": "XeGfx Setup", "Enabled": true, "ExecutablePath": b.executable,
            "MaxKernel": "", "MinKernel": "", "PlistPath": "Contents/Info.plist"]), at: before)
        log.append(Loc("Acrescentar o ", "Add ") + Loc(b.path))
    }
    // a newer version can need something the EFI does not have
    let have = loaded()
    for b in chosen.flatMap(\.bundles) { if let i = have[b.id], path(i) == b.path { for m in b.needs { guard let j = have[m], j < i else {
        throw EFIError("O \(b.path) precisa de \(m), ligado antes dele.", "\(b.path) needs \(m), enabled before it.") } } } }
}

// MARK: the folder

private struct EFIRecord: Codable { var app = appVersion, date = "", written = "", original = "", addedCores = false, added: [String]?, replaced: [String]?, rescue: Bool?, toolsFolder: Bool? }   // rescue: the tool was copied; toolsFolder: OC/Tools was made for it
private func sha(_ d: Data) -> String { SHA256.hash(data: d).map { String(format: "%02x", $0) }.joined() }
/// Only the contents: extended attributes would leave "._" files on a FAT stick.
private func copyTree(_ a: URL, _ b: URL) throws {
    let f = FileManager.default; var dir: ObjCBool = false; _ = f.fileExists(atPath: a.path, isDirectory: &dir)
    if dir.boolValue { try f.createDirectory(at: b, withIntermediateDirectories: true)
        for n in try f.contentsOfDirectory(atPath: a.path) { try copyTree(a.appendingPathComponent(n), b.appendingPathComponent(n)) }
    } else { try Data(contentsOf: a).write(to: b) }
}

struct EFIFolder {
    let oc: URL
    private var config: URL { oc.appendingPathComponent("config.plist") }
    private var backup: URL { oc.appendingPathComponent("config.before-xegfx-setup.plist") }
    private var record: URL { oc.appendingPathComponent("xegfx-setup.json") }
    private var cores: URL { oc.appendingPathComponent("Kexts/" + coresKext) }
    private var kexts: URL { oc.appendingPathComponent("Kexts") }
    var coresSource = Bundle.main.resourceURL?.appendingPathComponent(coresKext)
    private var oldKexts: URL { oc.appendingPathComponent("xegfx-setup-old-kexts") }
    private var tools: URL { oc.appendingPathComponent("Tools") }
    private var rescue: URL { tools.appendingPathComponent(rescueTool) }
    private func present() -> [String: Bundle1] {
        var r: [String: Bundle1] = [:]; for k in readKextFolder(kexts).good { for b in k.bundles { r[b.path] = b } }; return r }
    /// Takes out what was added and puts back what was replaced.
    private func restoreKexts(_ r: EFIRecord) throws {
        let f = FileManager.default
        for n in (r.added ?? []) + (r.addedCores ? [coresKext] : []) { let u = kexts.appendingPathComponent(n); if f.fileExists(atPath: u.path) { try f.removeItem(at: u) } }
        if r.rescue == true, f.fileExists(atPath: rescue.path) { try f.removeItem(at: rescue) }
        if r.toolsFolder == true, (try? f.contentsOfDirectory(atPath: tools.path))?.isEmpty == true { try f.removeItem(at: tools) }
        for n in r.replaced ?? [] { let a = oldKexts.appendingPathComponent(n), b = kexts.appendingPathComponent(n)
            guard f.fileExists(atPath: a.path) else { continue }
            if f.fileExists(atPath: b.path) { try f.removeItem(at: b) }; try copyTree(a, b) }
        if f.fileExists(atPath: oldKexts.path) { try f.removeItem(at: oldKexts) }
    }
    var changed: Bool { FileManager.default.fileExists(atPath: record.path) }

    /// Accepts the volume, its EFI folder or the OC folder.
    init(_ u: URL) throws {
        let f = FileManager.default
        guard let c = ["EFI/OC", "OC", ""].map({ $0.isEmpty ? u : u.appendingPathComponent($0) }).first(where: { f.fileExists(atPath: $0.appendingPathComponent("config.plist").path) && f.fileExists(atPath: $0.appendingPathComponent("OpenCore.efi").path) })
        else { throw EFIError("Não achei EFI/OC com config.plist e OpenCore.efi aqui.", "No EFI/OC with config.plist and OpenCore.efi here.") }
        oc = c.resolvingSymlinksInPath()
        var s = statfs(); guard statfs(oc.path, &s) == 0 else { throw EFIError("Não consegui ler o disco.", "Could not read the disk.") }
        let type = withUnsafeBytes(of: s.f_fstypename) { String(decoding: $0.prefix { $0 != 0 }, as: UTF8.self) }
        let device = withUnsafeBytes(of: s.f_mntfromname) { String(decoding: $0.prefix { $0 != 0 }, as: UTF8.self) }
        if refusesVolume(type: type, bus: diskProtocol(device)) { throw EFIError("Esta é a EFI do disco interno. O app só muda um pendrive ou uma cópia.", "This is the internal disk's EFI. The app only changes a USB stick or a copy.") }
    }
    var bootArgs: [String] {
        let r = (try? PropertyListSerialization.propertyList(from: Data(contentsOf: config), format: nil)) as? NSDictionary
        return ((r?.value(forKeyPath: "NVRAM.Add") as? NSDictionary)?[appleGUID] as? NSDictionary)?["boot-args"].flatMap { $0 as? String }?.split(separator: " ").map(String.init) ?? [] }
    func plan(_ chosen: EFIOptions) throws -> EFIPlan {
        var o = chosen; let here = present()
        if o.anchor {
            if o.amfi == .ready { o.remove.formUnion(bootArgs.filter { amfiIsOff([$0]) }); o.args.removeAll { amfiIsOff([$0]) } }   // without this the signature would protect nothing
            else if amfiIsOff(Array(o.remove)) {
                throw EFIError("Ainda não tire o amfi_get_out_of_my_way: o AMFI recusaria um driver, e a tela poderia ficar preta.",
                               "Do not take amfi_get_out_of_my_way out yet: AMFI would refuse a driver, and the screen could stay black.") }
            o.kexts = try anchorKexts(present: here) + o.kexts.filter { ![engineKext, anchorKext].contains($0.name) } }
        return try planEFI(try Data(contentsOf: config), o, coresPresent: FileManager.default.fileExists(atPath: cores.path), present: here, rescuePresent: FileManager.default.fileExists(atPath: rescue.path),
                           ours: coresSource.flatMap { readBundle($0, path: coresKext)?.version }) }

    /// `expected`: the plan the person saw. If the file changed in between, nothing is written.
    func apply(_ o: EFIOptions, expected: EFIPlan) throws {
        if changed { throw EFIError("Esta EFI já foi mudada pelo app. Desfaça antes.", "The app has already changed this EFI. Undo first.") }
        let f = FileManager.default, old = try Data(contentsOf: config), p = try plan(o)
        guard p.config == expected.config, p.copyCores == expected.copyCores, p.kexts == expected.kexts, p.copyRescue == expected.copyRescue else { throw EFIError("A EFI mudou depois da prévia. Confira de novo.", "The EFI changed after the preview. Check it again.") }
        guard !p.changes.isEmpty else { return }
        let source = coresSource, oldCores = p.copyCores && f.fileExists(atPath: cores.path)
        if p.copyCores, source.map({ f.fileExists(atPath: $0.path) }) != true { throw EFIError("Falta o \(coresKext) dentro do app.", "\(coresKext) is missing inside the app.") }
        let tool = Bundle.main.resourceURL.flatMap { try? Data(contentsOf: $0.appendingPathComponent(rescueTool)) }
        if p.copyRescue, tool == nil { throw EFIError("Falta o \(rescueTool) dentro do app.", "\(rescueTool) is missing inside the app.") }
        try old.write(to: backup)
        guard try Data(contentsOf: backup) == old else { throw EFIError("A cópia de segurança falhou. Nada mudou.", "The backup failed. Nothing changed.") }
        let there = p.kexts.map(\.name).filter { f.fileExists(atPath: kexts.appendingPathComponent($0).path) } + (oldCores ? [coresKext] : [])
        let r = EFIRecord(date: ISO8601DateFormatter().string(from: Date()), written: sha(p.config), original: sha(old), addedCores: p.copyCores && !oldCores, added: p.kexts.map(\.name).filter { !there.contains($0) }, replaced: there,
                          rescue: p.copyRescue, toolsFolder: p.copyRescue && !f.fileExists(atPath: tools.path))
        if f.fileExists(atPath: oldKexts.path) { try f.removeItem(at: oldKexts) }
        do { for n in there { try f.createDirectory(at: oldKexts, withIntermediateDirectories: true); try copyTree(kexts.appendingPathComponent(n), oldKexts.appendingPathComponent(n)) } }
        catch { try? f.removeItem(at: oldKexts); try? f.removeItem(at: backup); throw error }
        try JSONEncoder().encode(r).write(to: record)
        do {
            if p.copyCores, let s = source { if oldCores { try f.removeItem(at: cores) }; try copyTree(s, cores) }
            for k in p.kexts { let u = kexts.appendingPathComponent(k.name); if f.fileExists(atPath: u.path) { try f.removeItem(at: u) }; try copyTree(k.url, u) }
            if p.copyRescue, let t = tool { try f.createDirectory(at: tools, withIntermediateDirectories: true); try t.write(to: rescue)
                guard try Data(contentsOf: rescue) == t else { throw EFIError("O que foi gravado não confere.", "What was written does not match.") } }
            try p.config.write(to: config, options: .atomic)
            guard try Data(contentsOf: config) == p.config else { throw EFIError("O que foi gravado não confere.", "What was written does not match.") }
        } catch { try? old.write(to: config); if (try? restoreKexts(r)) != nil { try? f.removeItem(at: record); try? f.removeItem(at: backup) }; throw error }
        sync()
    }
    func undo() throws {
        guard let r = try? JSONDecoder().decode(EFIRecord.self, from: Data(contentsOf: record)) else { throw EFIError("Não há o que desfazer aqui.", "There is nothing to undo here.") }
        let now = sha(try Data(contentsOf: config)), old = try Data(contentsOf: backup)
        guard sha(old) == r.original else { throw EFIError("A cópia de segurança foi alterada. Nada mudou.", "The backup was altered. Nothing changed.") }
        guard now == r.written || now == r.original else { throw EFIError("O config.plist foi editado depois do app. Para não perder a edição, desfaça à mão com config.before-xegfx-setup.plist.",
            "config.plist was edited after the app. To keep that edit, undo by hand with config.before-xegfx-setup.plist.") }
        try old.write(to: config, options: .atomic)
        guard try Data(contentsOf: config) == old else { throw EFIError("O que foi gravado não confere.", "What was written does not match.") }
        try restoreKexts(r)
        try FileManager.default.removeItem(at: record); try FileManager.default.removeItem(at: backup); sync()
    }
}
/// A FAT volume is accepted only on USB, a memory card or a disk image. "Internal" is not asked: on a Hackintosh an internal SATA disk
/// can be reported as external.
func refusesVolume(type: String, bus: String?) -> Bool { ["msdos", "exfat"].contains(type) && !["USB", "Secure Digital", "Virtual Interface"].contains(bus ?? "") }
func diskProtocol(_ device: String) -> String? {
    guard let s = DASessionCreate(nil), let d = DADiskCreateFromBSDName(nil, s, device), let i = DADiskCopyDescription(d) as? [String: Any] else { return nil }
    return i[kDADiskDescriptionDeviceProtocolKey as String] as? String
}

/// OpenCore's path of the NVIDIA GPU: each PCI device above it, by "device,function".
func nvidiaPath() -> String? {
    var it: io_iterator_t = 0
    guard IOServiceGetMatchingServices(kIOMainPortDefault, IOServiceMatching("IOPCIDevice"), &it) == KERN_SUCCESS else { return nil }
    defer { IOObjectRelease(it) }
    func prop(_ e: io_registry_entry_t, _ k: String) -> Any? { IORegistryEntryCreateCFProperty(e, k as CFString, kCFAllocatorDefault, 0)?.takeRetainedValue() }
    while case let d = IOIteratorNext(it), d != 0 {
        defer { IOObjectRelease(d) }
        guard le(prop(d, "vendor-id")) == 0x10de, le(prop(d, "class-code")) >> 16 == 3 else { continue }
        var parts: [String] = [], e = d; IOObjectRetain(e)
        while true {
            if IOObjectConformsTo(e, "IOPCIDevice") != 0 {
                var loc = [CChar](repeating: 0, count: 128)
                guard IORegistryEntryGetLocationInPlane(e, kIOServicePlane, &loc) == KERN_SUCCESS else { IOObjectRelease(e); return nil }
                let n = String(cString: loc).split(separator: ",").compactMap { Int($0, radix: 16) }
                guard let dev = n.first else { IOObjectRelease(e); return nil }
                parts.insert(String(format: "Pci(0x%X,0x%X)", dev, n.count > 1 ? n[1] : 0), at: 0)
            }
            var up: io_registry_entry_t = 0
            let ok = IORegistryEntryGetParentEntry(e, kIOServicePlane, &up) == KERN_SUCCESS
            IOObjectRelease(e); if !ok { break }; e = up
        }
        return "PciRoot(0x0)/" + parts.joined(separator: "/")
    }
    return nil
}

/// --efi plan|apply|undo <folder> [--rescue] [--video] [--cores] [--nvidia-off] [--arg a]... [--remove a]... [--kexts folder]
func efiCommand(_ a: [String]) -> Int32 {
    guard a.count >= 2 else { print("--efi plan|apply|undo <folder> [--video] [--cores] [--nvidia-off] [--arg a]"); return 2 }
    var o = EFIOptions(video: a.contains("--video"), cores: a.contains("--cores"), nvidiaOff: a.contains("--nvidia-off"), nvidiaPath: nvidiaPath(), rescue: a.contains("--rescue"), anchor: a.contains("--anchor"))
    if o.anchor { o.amfi = readAMFIStep() }
    for (i, x) in a.enumerated() where i + 1 < a.count { if x == "--arg" { o.args.append(a[i + 1]) } else if x == "--remove" { o.remove.insert(a[i + 1]) } else if x == "--kexts" { o.kexts = readKextFolder(URL(fileURLWithPath: a[i + 1])).good } }
    do {
        let f = try EFIFolder(URL(fileURLWithPath: a[1]))
        if a[0] == "undo" { try f.undo(); print("undone"); return 0 }
        let p = try f.plan(o); p.changes.forEach { print("-", $0.e) }
        if a[0] == "apply" { try f.apply(o, expected: p); print("applied") }
        return 0
    } catch { print("error:", (error as? EFIError)?.text.e ?? error.localizedDescription); return 1 }
}
