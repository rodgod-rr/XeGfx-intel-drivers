import Foundation
import Metal

enum Status: String, Codable { case ok, info, warning, failure }
struct Check: Codable, Identifiable { var id: String, title: Loc, status: Status, detail: Loc }
enum Level: String, Codable { case recommended, reported, experimental, caution, unsupported }
struct Module: Codable, Identifiable { var id: String, name: String, level: Level, reason: Loc, installed: Bool }
struct Diagnosis: Codable {
    var schema = 1, app = appVersion, date = "", machine = Machine(), modules: [Module] = [], checks: [Check] = [], bootArgs: [String] = [], passed = false
}

// What is known per model. Only results from a real machine go here; everything else stays experimental.
private let gpuKnown: [String: (Level, String, String)] = [
    "a78b": (.recommended, "testada todos os dias num Dell G15 5530", "in daily use on a Dell G15 5530"),
    "46a8": (.recommended, "confirmada na 0.1.6 num Vivobook 15", "confirmed with 0.1.6 on a Vivobook 15"),
    "9a49": (.reported, "um relato de uso, na 0.1.5", "one working report, with 0.1.5"),
    "46a6": (.reported, "dois relatos de uso, o último na 0.2.2-beta.1", "two working reports, the latest with 0.2.2-beta.1"),
    "a7a0": (.reported, "dois relatos de uso, o último na 0.2.2-beta.1", "two working reports, the latest with 0.2.2-beta.1"),
    "46a3": (.reported, "um relato de uso, numa 0.2.2-beta.1 modificada", "one working report, with a modified 0.2.2-beta.1")]
private let cpuKnown: [(String, Level, String, String)] = [
    ("i5-13450HX", .recommended, "testado todos os dias", "in daily use"),
    ("i9-13900H", .reported, "há relato de uso", "reported by a user"), ("i7-12700F", .reported, "há relato de uso", "reported by a user"),
    ("i5-1235U", .reported, "há relato de uso", "reported by a user"), ("i7-1265U", .reported, "há relato de uso", "reported by a user"),
    ("i5-12450H", .reported, "há relato de uso", "reported by a user")]
let knownArgs = ["xegfx", "-xegfx", "xeintelfb", "-xeintelfb", "-xefb", "hc", "-hc", "nv", "-nvrm", "-nvoff", "-nvkms", "amfi", "ctrsmt", "-wegnoegpu", "ipc_control_port_options"]

func modules(_ m: Machine, kexts: Set<String>) -> [Module] {
    var g = Module(id: "xegfx", name: "XeGfx", level: .unsupported, reason: Loc("nenhuma GPU Intel compatível", "no supported Intel GPU"), installed: kexts.contains("org.watchthelight.XeGfx"))
    if let i = m.intelGPU {
        if let k = gpuKnown[i.id] { g.level = k.0; g.reason = "8086:\(i.id): " + Loc(k.1, k.2) }
        else if !i.family.isEmpty { g.level = .experimental; g.reason = "8086:\(i.id) (\(i.family)): " + Loc("nunca testada", "never tested") }
        else { g.reason = "8086:\(i.id): " + Loc("fora da lista do driver", "not in the driver's list") }
    }
    var h = Module(id: "hybridcores", name: "IntelHybridCores", level: .unsupported, reason: Loc("o processador não tem núcleos P e E", "the CPU has no P and E cores"),
                   installed: kexts.contains("io.github.rodgod-rr.IntelHybridCores"))
    if m.cpu.hybrid {
        let k = cpuKnown.first { c in m.cpu.name.split(separator: " ").contains { $0 == c.0 } }
        h.level = k?.1 ?? .experimental; h.reason = k.map { Loc($0.2, $0.3) } ?? Loc("processador nunca testado", "this CPU was never tested")
    }
    return [g, h]
}

/// Runs in a process of its own (--metal-test): a driver that crashes or hangs there does not take the app with it.
func amfiIsOff(_ a: [String]) -> Bool { a.contains { $0.hasPrefix("amfi_get_out_of_my_way=") && !$0.hasSuffix("=0") || $0 == "amfi=0x80" } }
func metalTest() -> Int32 {
    guard let d = MTLCopyAllDevices().first(where: { $0.name.contains("Intel") }) else { print("no Intel Metal device"); return 2 }
    let src = "#include <metal_stdlib>\nusing namespace metal; kernel void k(device uint *b [[buffer(0)]], uint i [[thread_position_in_grid]]) { b[i] = i * 3 + 7; }"
    let n = 65536
    guard let lib = try? d.makeLibrary(source: src, options: nil), let f = lib.makeFunction(name: "k"), let p = try? d.makeComputePipelineState(function: f),
          let b = d.makeBuffer(length: n * 4, options: .storageModeShared), let c = d.makeCommandQueue()?.makeCommandBuffer(), let e = c.makeComputeCommandEncoder()
    else { print("\(d.name): setup failed"); return 3 }
    e.setComputePipelineState(p); e.setBuffer(b, offset: 0, index: 0)
    e.dispatchThreadgroups(MTLSize(width: n / 32, height: 1, depth: 1), threadsPerThreadgroup: MTLSize(width: 32, height: 1, depth: 1))
    e.endEncoding(); c.commit(); c.waitUntilCompleted()
    let v = b.contents().bindMemory(to: UInt32.self, capacity: n)
    guard c.status == .completed, (0..<n).allSatisfy({ v[$0] == UInt32($0) * 3 + 7 }) else { print("\(d.name): wrong result"); return 4 }
    print(d.name); return 0
}

func diagnose() -> Diagnosis {
    var r = Diagnosis(); r.date = ISO8601DateFormatter().string(from: Date())
    let m = readMachine(); r.machine = m
    let loaded = Set(run("/usr/bin/kmutil", ["showloaded", "--list-only"]).out.split(separator: "\n").flatMap { $0.split(separator: " ") }.map(String.init).filter { $0.contains(".") })
    func has(_ s: String) -> Bool { loaded.contains { $0.lowercased().hasSuffix(s.lowercased()) } }
    let args = (sys("kern.bootargs") ?? "").split(separator: " ").map(String.init)
    r.bootArgs = args.filter { a in knownArgs.contains { a.hasPrefix($0) } }
    r.modules = modules(m, kexts: loaded)
    let video = r.modules[0], cores = r.modules[1]
    func add(_ id: String, _ t: Loc, _ s: Status, _ d: Loc) { r.checks.append(Check(id: id, title: t, status: s, detail: d)) }

    // the computer
    add("gpu", Loc("GPU compatível", "Supported GPU"), video.level == .unsupported ? .failure : video.level == .caution || video.level == .experimental ? .warning : .ok, video.reason)
    let major = Int(m.macOS.split(separator: ".").first ?? "") ?? 0
    add("macos", "macOS", major == 26 ? .ok : major == 15 ? .warning : .failure, "\(m.macOS) (\(m.build))" + (major == 26 ? "" : major == 15 ? Loc(": só dois relatos", ": two reports only") : Loc(": nunca testado", ": never tested")))
    add("opencore", "OpenCore", m.openCore == nil ? .warning : .ok, m.openCore.map { Loc($0) } ?? Loc("versão não informada (ExposeSensitiveData)", "version not exposed (ExposeSensitiveData)"))
    var csr: UInt32 = 0; _ = csr_get_active_config(&csr)
    add("sip", "SIP", csr & 1 == 1 ? .ok : .failure, Loc(String(format: "0x%x: ", csr)) + (csr & 1 == 1 ? Loc("permite kexts de terceiros", "third party kexts allowed") : Loc("não permite kexts de terceiros", "third party kexts not allowed")))
    let amfiOff = amfiIsOff(args)
    let helper = ["AMFIAnchor", "AMFIPass"].filter(has)
    add("amfi", "AMFI", amfiOff || !helper.isEmpty ? .ok : .warning, amfiOff ? Loc("desligado por boot-arg", "off, by boot argument") : helper.isEmpty
        ? Loc("ligado, sem AMFIPass nem AMFIAnchor: o plugin pode não carregar", "on, without AMFIPass or AMFIAnchor: the plugin may not load") : Loc(helper.joined(separator: ", ")))
    let bad = ["WhateverGreen", "WhateverXe", "NootedBlue", "NootedGreen", "XeGuC", "NMXGPU", "NMXAccel"].filter(has)
    add("conflicts", Loc("Kexts em conflito", "Conflicting kexts"), bad.isEmpty ? .ok : .failure, bad.isEmpty ? Loc("nenhum", "none") : Loc(bad.joined(separator: ", ")))
    if has("CpuTopologyRebuild") {
        add("ctr", "CpuTopologyRebuild", args.contains("ctrsmt=off") ? .info : .warning, Loc("use o IntelHybridCores no lugar dele (issue 7)", "use IntelHybridCores in its place (issue 7)")) }

    // the video driver, only when it is there
    if video.installed {
        let stage = sysInt("debug.xegfx_stage") ?? 0
        add("start", Loc("Partida do driver", "Driver start"), stage >= 7 ? .ok : .failure, Loc("etapa \(stage) de 7", "stage \(stage) of 7"))
        let guardVar = run("/usr/sbin/nvram", ["xegfx-boot-starts"])
        if guardVar.code == 0, guardVar.out.contains("%81") {
            add("guard", Loc("Trava de partida", "Boot guard"), .warning, Loc("uma partida falhou; o driver não liga sozinho", "a start failed; the driver does not start by itself")) }
        let ok = sysInt("debug.xeaccel_iop_ok") ?? 0, bad = sysInt("debug.xeaccel_iop_fail") ?? 0, lost = sysInt("debug.xeaccel_iop_xe_async_lost") ?? 0
        add("compose", Loc("Tela montada pela GPU", "Screen composed by the GPU"), ok > 0 ? .ok : .failure, Loc("\(ok) quadros", "\(ok) frames"))
        add("frames", Loc("Quadros perdidos", "Lost frames"), bad + lost == 0 ? .ok : .warning, "\(bad + lost)")
        let t = run(Bundle.main.executablePath ?? CommandLine.arguments[0], ["--metal-test"], timeout: 60)
        let tx = t.out.trimmingCharacters(in: .whitespacesAndNewlines)
        add("metal", Loc("Teste do Metal", "Metal test"), t.code == 0 ? .ok : .failure, t.code == 0 ? Loc(tx) : tx.isEmpty ? Loc("falhou ou não respondeu", "crashed or timed out") : Loc(tx))
    } else {
        add("driver", "XeGfx", .info, Loc("não instalado: só a compatibilidade foi conferida", "not installed: only compatibility was checked"))
    }
    if cores.installed {
        let s = sys("debug.hc_selftest") ?? ""
        add("cores", "IntelHybridCores", s.hasPrefix("ok") ? .ok : .warning, s.isEmpty ? Loc("sem resposta", "no answer") : Loc(String(s.prefix(60))))
    } else if m.cpu.hybrid { add("cores", "IntelHybridCores", .info, Loc("não instalado", "not installed")) }
    r.passed = !r.checks.contains { $0.status == .failure }
    return r
}
