import Foundation
import IOKit

let appVersion = "0.3.3-beta.1"
/// English unless the user chose another one in the app. Portuguese is in the sources, beside the English; Chinese is in lang/zh-Hans.strings.
let languages = [("en", "English"), ("pt", "Português"), ("zh", "简体中文")]
var appLanguage: String { let s = UserDefaults.standard.string(forKey: "language"); return languages.first { $0.0 == s }?.0 ?? "en" }
var pt: Bool { appLanguage == "pt" }
var numberLocale: Locale { Locale(identifier: ["pt": "pt_BR", "zh": "zh_Hans_CN"][appLanguage] ?? "en_US") }
/// The Chinese texts, by their English one. One that is not there, or is empty, shows in English.
var chinese: [String: String] = Bundle.main.url(forResource: "zh-Hans", withExtension: "strings").flatMap { NSDictionary(contentsOf: $0) as? [String: String] } ?? [:]
/// An English text that is also the key of its translation: what the app puts in it is %@ there, so a translation can move it (%2$@ ... %1$@).
struct Key: ExpressibleByStringInterpolation {
    struct Parts: StringInterpolationProtocol {
        var key = "", text = "", values: [String] = []
        init(literalCapacity: Int, interpolationCount: Int) {}
        mutating func appendLiteral(_ s: String) { key += s; text += s }
        mutating func appendInterpolation<T>(_ v: T) { let s = "\(v)"; key += "%@"; text += s; values.append(s) }
    }
    let key: String, text: String, values: [String]
    init(stringLiteral s: String) { key = s; text = s; values = [] }
    init(stringInterpolation i: Parts) { key = i.key; text = i.text; values = i.values }
    var zh: String {
        guard let t = chinese[key], !t.isEmpty else { return text }
        var o = "", rest = t[...], n = 0
        while let r = rest.range(of: "%([0-9]+[$])?@", options: .regularExpression) {
            let i = Int(rest[r].dropFirst().dropLast(2)).map { $0 - 1 } ?? n; n += 1
            guard values.indices.contains(i) else { return text }
            o += rest[..<r.lowerBound] + (chinese[values[i]] ?? values[i]); rest = rest[r.upperBound...]
        }
        return n == values.count ? o + rest : text
    }
}
func L(_ p: String, _ e: Key) -> String { switch appLanguage { case "pt": return p; case "zh": return e.zh; default: return e.text } }
/// Text kept in every language: the window shows the user's, the report and the JSON are always in English.
struct Loc: Codable, ExpressibleByStringInterpolation {
    var p: String, e: String, z: String
    init(_ p: String, _ e: Key) { self.p = p; self.e = e.text; z = e.zh }
    init(_ s: String) { p = s; e = s; z = s }
    init(stringLiteral s: String) { self.init(s) }
    init(from d: Decoder) throws { self.init(try d.singleValueContainer().decode(String.self)) }
    func encode(to c: Encoder) throws { var s = c.singleValueContainer(); try s.encode(e) }
    var shown: String { switch appLanguage { case "pt": return p; case "zh": return z; default: return e } }
    static func + (a: Loc, b: Loc) -> Loc { var r = a; r.p += b.p; r.e += b.e; r.z += b.z; return r }
}

// MARK: reading, never writing

func sys(_ n: String) -> String? {
    var len = 0
    guard sysctlbyname(n, nil, &len, nil, 0) == 0, len > 0 else { return nil }
    len += 64   // a text built on each read can be longer the second time
    var b = [UInt8](repeating: 0, count: len)
    guard sysctlbyname(n, &b, &len, nil, 0) == 0 else { return nil }
    return String(decoding: b.prefix(len).prefix { $0 != 0 }, as: UTF8.self)
}
/// A log ring: NULs can be anywhere, and everything else is text.
func sysLog(_ n: String, lines: Int) -> [String] {
    var len = 0
    guard sysctlbyname(n, nil, &len, nil, 0) == 0, len > 0 else { return [] }
    var b = [UInt8](repeating: 0, count: len)
    guard sysctlbyname(n, &b, &len, nil, 0) == 0 else { return [] }
    return String(decoding: b.prefix(len).filter { $0 != 0 }, as: UTF8.self).split(separator: "\n").suffix(lines).map(String.init)
}
func sysInt(_ n: String) -> Int? {
    var v: Int64 = 0; var len = MemoryLayout<Int64>.size
    guard sysctlbyname(n, &v, &len, nil, 0) == 0 else { return nil }
    return len == 4 ? Int(Int32(truncatingIfNeeded: v)) : Int(v)
}
/// A command by absolute path, no shell. Output is read to the end before waiting, so a long one cannot block.
func run(_ path: String, _ args: [String], timeout: Double = 30) -> (code: Int32, out: String) {
    let p = Process(), o = Pipe()
    p.executableURL = URL(fileURLWithPath: path); p.arguments = args
    p.standardOutput = o; p.standardError = FileHandle.nullDevice; p.standardInput = FileHandle.nullDevice
    guard (try? p.run()) != nil else { return (-1, "") }
    let kill = DispatchWorkItem { if p.isRunning { p.terminate() } }
    DispatchQueue.global().asyncAfter(deadline: .now() + timeout, execute: kill)
    let d = o.fileHandleForReading.readDataToEndOfFile()
    p.waitUntilExit(); kill.cancel()
    return (p.terminationStatus, String(decoding: d, as: UTF8.self))
}
func services(_ cls: String) -> [[String: Any]] {
    var it: io_iterator_t = 0
    guard IOServiceGetMatchingServices(kIOMainPortDefault, IOServiceMatching(cls), &it) == 0 else { return [] }
    defer { IOObjectRelease(it) }
    var r: [[String: Any]] = []
    while case let s = IOIteratorNext(it), s != 0 {
        var p: Unmanaged<CFMutableDictionary>?
        if IORegistryEntryCreateCFProperties(s, &p, kCFAllocatorDefault, 0) == 0, let d = p?.takeRetainedValue() as? [String: Any] { r.append(d) }
        IOObjectRelease(s)
    }
    return r
}
func le(_ v: Any?) -> UInt32 { (v as? Data).map { $0.prefix(4).enumerated().reduce(0) { $0 | UInt32($1.element) << (8 * UInt32($1.offset)) } } ?? 0 }
func hex4(_ v: UInt16) -> String { String(format: "%04x", v) }

// MARK: the machine

struct CPU: Codable {
    var name = "", vendor = "", generation = "", family = 0, model = 0, stepping = 0, hybrid = false
    var physicalCores = 0, logicalCores = 0, perfLevels = 0, spoofedModel: Int?
}
struct GPU: Codable { var vendor = "", id = "", revision = 0, family = "", integrated = false, spoofedID: String? }
struct Machine: Codable {
    var cpu = CPU(), gpus: [GPU] = [], macOS = "", build = "", smbios = "", openCore: String?
    var intelGPU: GPU? { gpus.first { $0.vendor == "8086" && $0.integrated } }
}

private let cpuModels: [Int: String] = [0x8C: "Tiger Lake", 0x8D: "Tiger Lake-H", 0xA7: "Rocket Lake", 0x97: "Alder Lake-S/HX", 0x9A: "Alder Lake-P/U",
    0xBE: "Alder Lake-N", 0xB7: "Raptor Lake-S/HX", 0xBA: "Raptor Lake-P/U", 0xBF: "Raptor Lake-S", 0xAA: "Meteor Lake", 0xAC: "Meteor Lake",
    0xC5: "Arrow Lake", 0xC6: "Arrow Lake-S", 0xB5: "Arrow Lake-U"]

func readCPU() -> CPU {
    var c = CPU()
    func text(_ regs: [UInt32]) -> String {
        String(decoding: regs.flatMap { r in (0..<4).map { UInt8(truncatingIfNeeded: r >> (8 * UInt32($0))) } }.prefix { $0 != 0 }, as: UTF8.self) }
    c.vendor = text([xs_cpuid(0, 0, 1), xs_cpuid(0, 0, 3), xs_cpuid(0, 0, 2)])
    let a = xs_cpuid(1, 0, 0), fam = Int(a >> 8 & 15)
    c.family = fam == 15 ? fam + Int(a >> 20 & 255) : fam
    c.model = Int(a >> 4 & 15) + (fam == 6 || fam == 15 ? Int(a >> 16 & 15) << 4 : 0)
    c.stepping = Int(a & 15)
    c.hybrid = c.vendor == "GenuineIntel" && xs_cpuid(7, 0, 3) >> 15 & 1 == 1
    c.name = (sys("machdep.cpu.brand_string") ?? "?").trimmingCharacters(in: .whitespaces)
    c.generation = c.vendor == "GenuineIntel" && c.family == 6 ? cpuModels[c.model] ?? "" : ""
    c.physicalCores = sysInt("hw.physicalcpu") ?? 0; c.logicalCores = sysInt("hw.logicalcpu") ?? 0; c.perfLevels = sysInt("hw.nperflevels") ?? 0
    if let m = sysInt("machdep.cpu.model"), m != c.model { c.spoofedModel = m }
    return c
}
/// The device-id can be the fake one from the OpenCore config; "compatible" was written before it and keeps the real ID.
func readGPUs() -> [GPU] {
    services("IOPCIDevice").compactMap { d in
        guard le(d["class-code"]) >> 16 == 3 else { return nil }
        let ven = UInt16(truncatingIfNeeded: le(d["vendor-id"])), shown = UInt16(truncatingIfNeeded: le(d["device-id"]))
        let names = (d["compatible"] as? Data).map { String(decoding: $0, as: UTF8.self).split(separator: "\0").map(String.init) } ?? []
        let ids = names.filter { $0.hasPrefix("pci\(String(ven, radix: 16)),") }.compactMap { UInt16($0.split(separator: ",").last ?? "", radix: 16) }
        let real = ids.first { gpuFamilies[$0] != nil } ?? (shown == 0xffff ? ids.first { $0 != 0xffff } : nil) ?? shown
        var g = GPU(vendor: hex4(ven), id: hex4(real), revision: Int(le(d["revision-id"])))
        g.integrated = ven == 0x8086 && (d["pcidebug"] as? String ?? "").hasPrefix("0:2:0")
        g.family = ven == 0x8086 ? gpuFamilies[real] ?? "" : ven == 0x10de ? "NVIDIA" : ven == 0x1002 ? "AMD" : ""
        if real != shown { g.spoofedID = hex4(shown) }
        return g
    }.sorted { $0.integrated && !$1.integrated }
}
func readMachine() -> Machine {
    var m = Machine()
    m.cpu = readCPU(); m.gpus = readGPUs(); m.smbios = sys("hw.model") ?? ""
    m.macOS = sys("kern.osproductversion") ?? ""; m.build = sys("kern.osversion") ?? ""
    let oc = run("/usr/sbin/nvram", ["4D1FDA02-38C7-4A6A-9CC6-4BCCA8B30102:opencore-version"])
    if oc.code == 0 { m.openCore = oc.out.split(separator: "\t").last.map { $0.trimmingCharacters(in: .whitespacesAndNewlines) } }
    return m
}

/// What to do about opening at login. The bar is only there while the app runs, so with a bar the app opens at login, unless the
/// user turned that off. At a start it is done once only: who takes the app out in System Settings must not find it there again.
enum LoginStep { case none, add, remove }
func loginStep(bar: Bool, refused: Bool, done: Bool, starting: Bool, enabled: Bool) -> LoginStep {
    if starting { return bar && !refused && !done && !enabled ? .add : .none }
    return bar ? (refused || enabled ? .none : .add) : (enabled ? .remove : .none)
}
