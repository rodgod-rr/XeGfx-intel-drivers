import AppKit
import IOKit

let supportFolder = FileManager.default.homeDirectoryForCurrentUser.appendingPathComponent("Library/Application Support/XeGfx Setup")
let issuePage = "https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/new"

/// Takes out what identifies the person or this one computer. The report is also built only from named fields.
func redact(_ s: String) -> String {
    var r = s
    for (p, t) in [("[0-9A-Fa-f]{8}-([0-9A-Fa-f]{4}-){3}[0-9A-Fa-f]{12}", "<uuid>"), ("\\b([0-9A-Fa-f]{2}[:-]){5}[0-9A-Fa-f]{2}\\b", "<mac>"),
                   ("/Users/[^/\\s]+", "/Users/<user>"), ("\\b(\\d{1,3}\\.){3}\\d{1,3}\\b(?!\\))", "<ip>"), ("[\\w.+-]+@[\\w-]+\\.[A-Za-z]{2,}", "<email>")] {
        r = r.replacingOccurrences(of: p, with: t, options: .regularExpression) }
    let ex = services("IOPlatformExpertDevice").first ?? [:]
    let board = ex["board-serial-number"] as? String
    let names: [(String?, String)] = [(ex["IOPlatformSerialNumber"] as? String, "<serial>"), (board, "<serial>"), (NSFullUserName(), "<name>"), (NSUserName(), "<user>"),
        (Host.current().localizedName, "<host>"), (sys("kern.hostname")?.split(separator: ".").first.map(String.init), "<host>")]
    for (n, t) in names { if let n, n.count > 2 {
        r = r.replacingOccurrences(of: "(?<![A-Za-z0-9])" + NSRegularExpression.escapedPattern(for: n) + "(?![A-Za-z0-9])", with: t, options: [.regularExpression, .caseInsensitive]) } }
    return r
}

/// The machine data later steps of the app read: what was found, what suits it, and the checks.
func machineJSON(_ d: Diagnosis) -> Data {
    let e = JSONEncoder(); e.outputFormatting = [.prettyPrinted, .sortedKeys, .withoutEscapingSlashes]
    return Data(redact(String(decoding: (try? e.encode(d)) ?? Data(), as: UTF8.self)).utf8)
}

/// Always in English: it is read by whoever answers the issue.
func reportText(_ d: Diagnosis) -> String {
    let m = d.machine, c = m.cpu
    var o = ["XeGfx Setup \(d.app) | \(d.date) | \(d.passed ? "PASSED" : "FAILED")",
        "cpu      \(c.name) | family \(c.family) model \(c.model) stepping \(c.stepping) \(c.generation)\(c.hybrid ? ", hybrid" : "") | \(c.physicalCores) cores, \(c.logicalCores) threads, \(c.perfLevels) levels" + (c.spoofedModel.map { " | macOS sees model \($0)" } ?? "")]
    for g in m.gpus { o.append("gpu      \(g.vendor):\(g.id) rev \(g.revision) \(g.family)\(g.integrated ? ", integrated" : "")" + (g.spoofedID.map { " | macOS sees \($0)" } ?? "")) }
    o += ["macOS    \(m.macOS) (\(m.build)) | \(m.smbios) | OpenCore \(m.openCore ?? "unknown")", "args     \(d.bootArgs.joined(separator: " "))"]
    o += d.modules.map { "module   \($0.id): \($0.level.rawValue)\($0.installed ? ", installed" : "")" }
    o.append("checks"); o += d.checks.map { "  [\($0.status.rawValue)] \($0.id): \($0.detail.e)" }
    let kexts = run("/usr/bin/kmutil", ["showloaded", "--list-only"]).out.split(separator: "\n").compactMap { l -> String? in
        guard let r = l.range(of: "(org\\.watchthelight|org\\.xegfx|com\\.nullmoth|io\\.github\\.rodgod-rr|as\\.vit9696\\.(Lilu|Whatever)|com\\.dhinakg\\.AMFIPass|org\\.b00t0x)[A-Za-z0-9.-]* \\([^)]*\\)", options: .regularExpression) else { return nil }
        return "  " + l[r] }
    if !kexts.isEmpty { o.append("kexts"); o += kexts }
    let counters = run("/usr/sbin/sysctl", ["-a"]).out.split(separator: "\n").filter { $0.range(of: "^debug\\.(xegfx|xeaccel|xefb|hc)_", options: .regularExpression) != nil && !$0.contains("_log") }
    if !counters.isEmpty { o.append("counters"); o += counters.map { "  " + $0.prefix(200) } }
    for (t, n, k) in [("driver log", "debug.xegfx_log", 150), ("cores log", "debug.hc_log", 40)] {
        let l = sysLog(n, lines: k); if !l.isEmpty { o.append(t); o += l.map { "  " + $0.prefix(240) } } }
    return redact(o.joined(separator: "\n") + "\n")
}

/// machine.json only after a pass, so later steps can trust it; the report in both cases, because a failure is what needs reading.
func save(_ d: Diagnosis, report: String) throws -> [URL] {
    try FileManager.default.createDirectory(at: supportFolder, withIntermediateDirectories: true)
    let r = supportFolder.appendingPathComponent("report.txt"), j = supportFolder.appendingPathComponent("machine.json")
    try report.write(to: r, atomically: true, encoding: .utf8)
    if d.passed { try machineJSON(d).write(to: j, options: .atomic); return [j, r] }
    try? FileManager.default.removeItem(at: j); return [r]
}

/// Nothing is uploaded by the app: it opens GitHub's own form, and the person pastes, reads and publishes.
func openIssue(_ d: Diagnosis, report: String) {
    NSPasteboard.general.clearContents(); NSPasteboard.general.setString(report, forType: .string)
    var u = URLComponents(string: issuePage)!
    u.queryItems = [URLQueryItem(name: "template", value: "1-test-report.yml"),
                    URLQueryItem(name: "title", value: "[Test] \(d.machine.cpu.name), 8086:\(d.machine.intelGPU?.id ?? "none"): \(d.passed ? "diagnosis passed" : "diagnosis failed")")]
    if let url = u.url { NSWorkspace.shared.open(url) }
}
