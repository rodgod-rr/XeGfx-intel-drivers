import SwiftUI
import IOKit

// MARK: readings

struct GPUReading: Identifiable { var id: String, name: String, use: Double? = nil, clock: Double? = nil, detail: [(String, Double)] = [], mhz: Int? = nil, temp: Double? = nil, vram: UInt64? = nil, note = "" }
struct Reading {
    var cores: [Double] = [], isE: [Bool] = [], cpu = 0.0, cpuTemp: Double?
    var ramTotal: UInt64 = 0, ramUsed: UInt64 = 0, wired: UInt64 = 0, compressed: UInt64 = 0, swap: UInt64 = 0
    var gpus: [GPUReading] = []
    var ramPercent: Double { ramTotal > 0 ? 100 * Double(ramUsed) / Double(ramTotal) : 0 }
}

/// Everything here is readable by a normal user, and none of it wakes a sleeping GPU.
final class Sampler {
    private var ticks: [[UInt32]] = [], busy: [String: Double] = [:]
    private let machine: [GPU]
    private lazy var eMask: UInt64 = {      // IntelHybridCores tells which CPUs are E cores; without it the types are not known
        guard let s = sys("debug.hc_stat"), let r = s.range(of: " E 0x[0-9a-f]+", options: .regularExpression) else { return 0 }
        return UInt64(s[r].dropFirst(5), radix: 16) ?? 0
    }()
    init(_ gpus: [GPU]) { machine = gpus }

    func read() -> Reading {
        var r = Reading()
        var n: natural_t = 0, info: processor_info_array_t?, c: mach_msg_type_number_t = 0
        let host = mach_host_self(); defer { mach_port_deallocate(mach_task_self_, host) }
        if host_processor_info(host, PROCESSOR_CPU_LOAD_INFO, &n, &info, &c) == 0, let info {
            let now = (0..<Int(n)).map { i in (0..<4).map { UInt32(bitPattern: info[i * 4 + $0]) } }
            vm_deallocate(mach_task_self_, vm_address_t(bitPattern: info), vm_size_t(Int(c) * MemoryLayout<integer_t>.stride))
            if ticks.count == now.count {
                r.cores = zip(now, ticks).map { a, b in
                    let d = zip(a, b).map { Double($0 &- $1) }, all = d.reduce(0, +)
                    return all > 0 ? 100 * (all - d[Int(CPU_STATE_IDLE)]) / all : 0 }
            } else { r.cores = now.map { _ in 0 } }
            ticks = now
            r.isE = r.cores.indices.map { $0 < 64 && eMask >> UInt64($0) & 1 == 1 }
            r.cpu = r.cores.isEmpty ? 0 : r.cores.reduce(0, +) / Double(r.cores.count)
        }
        r.cpuTemp = (["TC0P", "TC0D", "TC0E", "TC0F", "TCXC"] as [String]).lazy.map { (k: String) in k.withCString { xs_smc_temp($0) } }.first { $0 > 5 && $0 < 125 }

        var vm = vm_statistics64(), vc = mach_msg_type_number_t(MemoryLayout<vm_statistics64>.stride / MemoryLayout<integer_t>.stride)
        let ok = withUnsafeMutablePointer(to: &vm) { $0.withMemoryRebound(to: integer_t.self, capacity: Int(vc)) { host_statistics64(host, HOST_VM_INFO64, $0, &vc) } }
        r.ramTotal = ProcessInfo.processInfo.physicalMemory
        if ok == 0 {
            let page = UInt64(vm_kernel_page_size)
            r.wired = UInt64(vm.wire_count) * page; r.compressed = UInt64(vm.compressor_page_count) * page
            // as Activity Monitor: app memory + wired + compressed
            let app = UInt64(vm.internal_page_count) - min(UInt64(vm.internal_page_count), UInt64(vm.purgeable_count))
            r.ramUsed = min(r.ramTotal, app * page + r.wired + r.compressed)
        }
        var sw = xsw_usage(), sl = MemoryLayout<xsw_usage>.size
        if sysctlbyname("vm.swapusage", &sw, &sl, nil, 0) == 0 { r.swap = sw.xsu_used }
        r.gpus = readUse()
        return r
    }

    private func readUse() -> [GPUReading] {
        let acc = accelerators()
        return machine.map { g in
            let mine = acc.first { $0.pci == "\(g.vendor):\(g.spoofedID ?? g.id)" }, st = mine?.stats ?? [:]
            func num(_ k: String) -> Double? { (st[k] as? NSNumber)?.doubleValue }
            var o = GPUReading(id: g.vendor + g.id, name: "\(["8086": "Intel", "10de": "NVIDIA", "1002": "AMD"][g.vendor] ?? g.vendor) \(g.family == "NVIDIA" || g.family == "AMD" ? "" : g.family) \(g.id)".replacingOccurrences(of: "  ", with: " "))
            o.use = num("Device Utilization %"); o.temp = num("Temperature(C)").flatMap { $0 > 0 ? $0 : nil }; o.vram = mine?.vram
            if mine?.asleep == true {   // the driver keeps the last reading while the GPU sleeps, so it is not shown
                o.use = 0; o.temp = nil; o.note = L("Dormindo.", "Asleep."); return o }
            if g.vendor == "8086", g.integrated {
                let f = sys("debug.xegfx_freq")
                o.mhz = field(f, "act").map(Int.init)
                if let a = field(f, "act"), let top = field(f, "RP0"), top > 0 { o.clock = min(100, 100 * a / top) }
                if let s = sys("debug.xegfx_busy"), let now = field(s, "now") {
                    let engines = [("render", "3D"), ("compute", L("Cálculo", "Compute")), ("video", L("Vídeo", "Video")), ("copy", L("Cópia", "Copy"))]
                    let dt = now - (busy["now"] ?? now)
                    for (k, t) in engines { let v = field(s, k) ?? 0
                        if dt > 0, let b = busy[k] { o.detail.append((t, min(100, max(0, 100 * (v - b) / dt)))) }
                        busy[k] = v }
                    busy["now"] = now
                    if let m = o.detail.map(\.1).max() { o.use = m }
                    o.detail.removeAll { $0.0 == L("Cálculo", "Compute") && $0.1 == 0 }
                }
                if o.use == nil && busy["now"] == nil { o.note = L("O uso aparece a partir do XeGfx 0.2.0.", "Usage appears from XeGfx 0.2.0 on.") }
            } else if mine == nil { o.note = L("Sem driver de aceleração.", "No acceleration driver.") }
            else { for (k, t) in [("GPU Video Engine Utilization %", L("Vídeo", "Video")), ("GPU Memory Utilization %", L("Memória", "Memory"))] { if let v = num(k) { o.detail.append((t, v)) } } }
            return o
        }
    }
    private func field(_ s: String?, _ k: String) -> Double? {
        guard let w = s?.split(separator: " "), let i = w.firstIndex(where: { $0 == k }), i + 1 < w.count else { return nil }
        return Double(w[i + 1])
    }
    private func accelerators() -> [(pci: String, stats: [String: Any], vram: UInt64?, asleep: Bool)] {
        var it: io_iterator_t = 0
        guard IOServiceGetMatchingServices(kIOMainPortDefault, IOServiceMatching("IOAccelerator"), &it) == 0 else { return [] }
        defer { IOObjectRelease(it) }
        var out: [(pci: String, stats: [String: Any], vram: UInt64?, asleep: Bool)] = []
        while case let s = IOIteratorNext(it), s != 0 {
            defer { IOObjectRelease(s) }
            func up(_ k: String) -> Any? { IORegistryEntrySearchCFProperty(s, kIOServicePlane, k as CFString, kCFAllocatorDefault, IOOptionBits(kIORegistryIterateRecursively | kIORegistryIterateParents)) }
            let st = IORegistryEntryCreateCFProperty(s, "PerformanceStatistics" as CFString, kCFAllocatorDefault, 0)?.takeRetainedValue() as? [String: Any] ?? [:]
            let ven = UInt16(truncatingIfNeeded: le(up("vendor-id"))), dev = UInt16(truncatingIfNeeded: le(up("device-id")))
            out.append(("\(hex4(ven)):\(hex4(dev))", st, ven == 0x8086 ? nil : (up("VRAM,totalMB") as? NSNumber).map { $0.uint64Value << 20 }, (up("NVRMGC6") as? NSNumber)?.boolValue ?? false))
        }
        return out
    }
}

// MARK: the window

private func gb(_ b: UInt64) -> String { String(format: "%.1f GB", locale: numberLocale, Double(b) / 1_073_741_824) }
private func pct(_ v: Double) -> String { "\(Int(v.rounded())) %" }
private func heat(_ v: Double) -> Color { v < 60 ? .green : v < 85 ? .orange : .red }

struct Meter: View {
    var value: Double, color: Color
    var body: some View { GeometryReader { g in ZStack(alignment: .leading) { Capsule().fill(.quaternary); Capsule().fill(color).frame(width: max(4, g.size.width * min(1, value / 100))) } }.frame(height: 7) }
}
struct Spark: View {
    var values: [Double], color: Color
    var body: some View {
        GeometryReader { g in
            let step = g.size.width / 59, x0 = g.size.width - step * CGFloat(max(0, values.count - 1))
            let line = Path { p in for (i, v) in values.enumerated() { let q = CGPoint(x: x0 + step * CGFloat(i), y: g.size.height * (1 - min(1, v / 100))); i == 0 ? p.move(to: q) : p.addLine(to: q) } }
            line.stroke(color, style: StrokeStyle(lineWidth: 1.5, lineJoin: .round))
        }.frame(height: 34).background(.quaternary.opacity(0.4)).clipShape(RoundedRectangle(cornerRadius: 4)).accessibilityHidden(true)
    }
}

struct MonitorView: View {
    var compact = false
    @ObservedObject private var feed = Feed.shared
    private var r: Reading { feed.reading }
    private var machine: Machine { feed.machine }

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 16) {
                card(L("Processador", "CPU"), machine.cpu.name, r.cpu, "cpu", .blue, extra: r.cpuTemp.map { "\(Int($0.rounded())) °C" }) { cores }
                ForEach(r.gpus) { g in
                    card("GPU", g.name, g.use, g.id, g.name.hasPrefix("NVIDIA") ? .green : g.name.hasPrefix("AMD") ? .red : .cyan,
                         extra: [g.temp.map { "\(Int($0.rounded())) °C" }, g.mhz.map { "\($0) MHz" }, g.vram.map { "VRAM \(gb($0))" }].compactMap { $0 }.joined(separator: " · ")) {
                        ForEach(g.detail, id: \.0) { d in HStack { Text(d.0).frame(width: 70, alignment: .leading); Meter(value: d.1, color: heat(d.1)); Text(pct(d.1)).monospacedDigit().frame(width: 48, alignment: .trailing) }.font(.callout) }
                        if g.use == nil, g.clock != nil {
                            Text(L("Clock, em relação ao máximo", "Clock, relative to the maximum")).font(.callout)
                            Spark(values: feed.history[g.id + ".clock"] ?? [], color: .cyan)
                        }
                        if !g.note.isEmpty { Text(g.note).font(.callout).foregroundStyle(.secondary) }
                    }
                }
                card(L("Memória RAM", "RAM"), L("\(gb(r.ramUsed)) de \(gb(r.ramTotal))", "\(gb(r.ramUsed)) of \(gb(r.ramTotal))"), r.ramPercent, "ram", .purple, extra: nil) {
                    Text(L("Do sistema \(gb(r.wired)) · comprimida \(gb(r.compressed)) · swap \(gb(r.swap))", "Wired \(gb(r.wired)) · compressed \(gb(r.compressed)) · swap \(gb(r.swap))")).font(.callout).foregroundStyle(.secondary)
                }
            }.padding(compact ? 12 : 20)
        }.onAppear { feed.open() }.onDisappear { feed.close() }
    }
    private var cores: some View {
        VStack(alignment: .leading, spacing: 6) {
            LazyVGrid(columns: Array(repeating: GridItem(.flexible(), spacing: 6), count: 8), spacing: 6) {
                ForEach(Array(r.cores.enumerated()), id: \.offset) { i, v in
                    VStack(spacing: 2) { Text(pct(v)).font(.caption).monospacedDigit(); Meter(value: v, color: heat(v)); Text(r.isE.contains(true) ? (r.isE[i] ? "E" : "P") : "\(i + 1)").font(.caption2).foregroundStyle(.secondary) }
                }
            }
        }
    }
    @ViewBuilder private func card<C: View>(_ t: String, _ sub: String, _ v: Double?, _ key: String, _ c: Color, extra: String?, @ViewBuilder _ content: () -> C) -> some View {
        GroupBox {
            VStack(alignment: .leading, spacing: 8) {
                HStack(alignment: .firstTextBaseline) { Text(t).bold(); Text(sub).foregroundStyle(.secondary).lineLimit(1); Spacer()
                    if let extra, !extra.isEmpty { Text(extra).foregroundStyle(.secondary).monospacedDigit() }
                    Text(v.map(pct) ?? "–").font(.title2.bold()).monospacedDigit().foregroundStyle(v == nil ? .secondary : c) }
                if v != nil { Spark(values: feed.history[key] ?? [], color: c) }
                content()
            }.padding(6)
        }
    }
}
/// --monitor [seconds]: the same readings as text, one line a second.
func monitorText(_ n: Int) {
    let s = Sampler(readGPUs()); _ = s.read()
    for _ in 0..<n { sleep(1); let r = s.read()
        print("cpu \(pct(r.cpu)) \(r.cpuTemp.map { "\(Int($0)) C" } ?? "-") | ram \(gb(r.ramUsed)) swap \(gb(r.swap)) | " + r.gpus.map { g in "\(g.name): \(g.use.map(pct) ?? "-") \(g.mhz.map { "\($0) MHz" } ?? "") \(g.temp.map { "\(Int($0)) C" } ?? "") \(g.vram.map(gb) ?? "") \(g.detail.map { "\($0.0) \(pct($0.1))" }.joined(separator: " "))" }.joined(separator: " | ")) }
}
