import Foundation

/// Other kexts: whatever the person drops in this folder can go to the test EFI.
let kextFolder = UserDefaults.standard.string(forKey: "kextFolder").map { URL(fileURLWithPath: $0) } ?? supportFolder.appendingPathComponent("Kexts")

/// One bundle: a kext, or a plugin inside it. `path` is how OpenCore names it, from OC/Kexts.
struct Bundle1: Equatable { var path: String, id: String, version: String, executable: String, needs: [String] }
struct Dropped: Equatable, Identifiable { var url: URL, bundles: [Bundle1]; var name: String { url.lastPathComponent }; var id: String { url.path } }

func readBundle(_ u: URL, path: String) -> Bundle1? {
    guard let d = try? Data(contentsOf: u.appendingPathComponent("Contents/Info.plist")), let p = (try? PropertyListSerialization.propertyList(from: d, format: nil)) as? [String: Any],
          let id = p["CFBundleIdentifier"] as? String, !id.isEmpty else { return nil }
    let x = p["CFBundleExecutable"] as? String ?? ""
    guard !x.contains("/"), x.isEmpty || FileManager.default.fileExists(atPath: u.appendingPathComponent("Contents/MacOS/" + x).path) else { return nil }
    let libs = Set((p["OSBundleLibraries"] as? [String: Any] ?? [:]).keys).union((p["OSBundleLibraries_x86_64"] as? [String: Any] ?? [:]).keys)
    return Bundle1(path: path, id: id, version: p["CFBundleShortVersionString"] as? String ?? p["CFBundleVersion"] as? String ?? "?", executable: x.isEmpty ? "" : "Contents/MacOS/" + x,
                   needs: libs.filter { !$0.hasPrefix("com.apple.") }.sorted())
}
/// The kext and its plugins; nil when it is not a complete kext.
func readKext(_ u: URL) -> Dropped? {
    guard let main = readBundle(u, path: u.lastPathComponent) else { return nil }
    let plug = u.appendingPathComponent("Contents/PlugIns")
    let more = ((try? FileManager.default.contentsOfDirectory(atPath: plug.path)) ?? []).filter { $0.hasSuffix(".kext") }.sorted()
        .compactMap { readBundle(plug.appendingPathComponent($0), path: "\(main.path)/Contents/PlugIns/\($0)") }
    return Dropped(url: u, bundles: [main] + more)
}
/// Good kexts, and the names of what could not be read.
func readKextFolder(_ f: URL) -> (good: [Dropped], bad: [String]) {
    let n = ((try? FileManager.default.contentsOfDirectory(atPath: f.path)) ?? []).filter { $0.hasSuffix(".kext") }.sorted()
    let r = n.map { ($0, readKext(f.appendingPathComponent($0))) }
    return (r.compactMap(\.1), r.filter { $0.1 == nil }.map(\.0))
}
