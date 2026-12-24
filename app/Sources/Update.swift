import Foundation
import CryptoKit

/// The XeGfx driver: what is installed, the newest release on GitHub, and installing it with the release's own script.
/// The network is used only when the person asks.

private let repo = "rodgod-rr/XeGfx-intel-drivers"; let driverHome = "/Library/XeGfx-G15"
/// The kext always says 0.0.48, so a release is recognised by the identity its linker gave the binary; signing again does not change it.
private let releaseIDs = ["F2F97A18-E523-3200-A548-C7B3B0CAB601": "0.1.0", "4487E84A-B39B-3794-906D-F8609E5EFE98": "0.1.1", "81F73BF3-120F-3B81-946B-1F9DDF0AF4EC": "0.1.2",
    "8F046DA0-B972-32E2-A278-E0D31837ECDD": "0.1.3", "EC6D3967-C5A7-3A16-9FAC-952E738A1B15": "0.1.4", "EB233621-DFFF-353D-8606-727BB2BABFD5": "0.1.5", "2305563E-231C-3113-AB45-603118AA05F0": "0.1.6"]

func machOUUID(_ d: Data) -> String? {
    func u32(_ o: Int) -> UInt32 { o + 4 <= d.count ? d[d.startIndex + o..<d.startIndex + o + 4].enumerated().reduce(0) { $0 | UInt32($1.element) << (8 * UInt32($1.offset)) } : 0 }
    guard u32(0) == 0xfeedfacf else { return nil }
    var o = 32
    for _ in 0..<min(u32(16), 512) {
        let size = Int(u32(o + 4)); guard size >= 8, o + size <= d.count else { return nil }
        if u32(o) == 0x1b, size >= 24 { return d.subdata(in: d.startIndex + o + 8..<d.startIndex + o + 24).withUnsafeBytes { UUID(uuid: $0.loadUnaligned(as: uuid_t.self)).uuidString } }
        o += size
    }
    return nil
}
enum Installed: Equatable { case none, release(String), build(String)   // build: made from the sources, "" when it does not say from which
    var shown: String { switch self { case .none: L("não instalado", "not installed"); case .release(let v): v
        case .build(let v): v.isEmpty ? L("compilação própria", "own build") : L("compilação própria", "own build") + " (\(v))" } } }
func installedDriver() -> Installed {
    guard let d = FileManager.default.contents(atPath: "/Library/Extensions/XeGfx.kext/Contents/MacOS/XeGfx") else { return .none }
    if let u = machOUUID(d), let v = releaseIDs[u] { return .release(v) }
    return readVersion((try? String(contentsOfFile: driverHome + "/VERSAO", encoding: .utf8)) ?? "")
}
func readVersion(_ s: String) -> Installed {
    let t = s.trimmingCharacters(in: .whitespacesAndNewlines)
    return t.range(of: "^v[0-9]+(\\.[0-9]+)+(-[0-9]+)?$", options: .regularExpression) != nil ? .release(String(t.dropFirst())) : .build(t) }
func isNewer(_ a: String, than b: String) -> Bool { a.compare(b, options: .numeric) == .orderedDescending }

struct Release: Equatable { var version: String, url: URL, size: Int, sha: String }
func parseRelease(_ d: Data) throws -> Release {
    guard let r = try? JSONSerialization.jsonObject(with: d) as? [String: Any], let tag = r["tag_name"] as? String, tag.range(of: "^v[0-9]+(\\.[0-9]+)+(-[0-9]+)?$", options: .regularExpression) != nil
    else { throw EFIError("O GitHub não respondeu como esperado.", "GitHub's answer was not as expected.") }
    let v = String(tag.dropFirst()), name = "XeGfx-\(v).zip"
    guard let a = (r["assets"] as? [[String: Any]])?.first(where: { $0["name"] as? String == name }), let u = (a["browser_download_url"] as? String).flatMap(URL.init(string:)),
          u.scheme == "https", u.host == "github.com", u.path == "/\(repo)/releases/download/\(tag)/\(name)",
          let g = a["digest"] as? String, g.range(of: "^sha256:[0-9a-f]{64}$", options: .regularExpression) != nil
    else { throw EFIError("A versão \(v) não tem um pacote que o app possa conferir.", "Version \(v) has no package the app can check.") }
    return Release(version: v, url: u, size: a["size"] as? Int ?? 0, sha: String(g.dropFirst(7)))
}
func latestRelease() async throws -> Release {
    var q = URLRequest(url: URL(string: "https://api.github.com/repos/\(repo)/releases/latest")!, cachePolicy: .reloadIgnoringLocalCacheData, timeoutInterval: 20)
    q.setValue("XeGfx-Setup", forHTTPHeaderField: "User-Agent")
    let (d, r) = try await URLSession.shared.data(for: q)
    guard (r as? HTTPURLResponse)?.statusCode == 200 else { throw EFIError("O GitHub não respondeu. Tente mais tarde.", "GitHub did not answer. Try again later.") }
    return try parseRelease(d)
}
func download(_ r: Release) async throws -> URL {
    let to = supportFolder.appendingPathComponent("XeGfx-\(r.version).zip"), f = FileManager.default
    func good() -> Bool { (try? Data(contentsOf: to, options: .mappedIfSafe)).map { SHA256.hash(data: $0).map { String(format: "%02x", $0) }.joined() == r.sha } ?? false }
    if good() { return to }
    let (t, a) = try await URLSession.shared.download(from: r.url)
    guard (a as? HTTPURLResponse)?.statusCode == 200 else { throw EFIError("O download falhou.", "The download failed.") }
    try f.createDirectory(at: supportFolder, withIntermediateDirectories: true); try? f.removeItem(at: to); try f.moveItem(at: t, to: to)
    guard good() else { try? f.removeItem(at: to); throw EFIError("O arquivo baixado não confere com o do GitHub. Nada foi instalado.", "The downloaded file does not match GitHub's. Nothing was installed.") }
    return to
}

// MARK: signing

/// How this Mac accepts the driver. A wrong answer here can end in a black screen, so without a clear yes the install is refused.
enum Signing: Equatable { case adHoc, own(String), appKey, refused }
func signing(authority: String?, amfiOff: Bool, helpers: [String], key: KeyState = .none) -> Signing {
    let ours = authority?.hasPrefix("XeGfx Setup ") == true
    if key == .accepted && (authority == nil || ours) { return .appKey }
    if ours { return amfiOff ? key == .none ? .adHoc : .appKey : .refused }   // signed by this app, but the key is not accepted on this boot
    if let a = authority { return .own(a) }                   // what works here today was signed with a certificate
    if helpers.contains("AMFIAnchor") && !amfiOff { return .own("AMFIAnchor") }
    return amfiOff || helpers.contains("AMFIPass") ? .adHoc : .refused }
func driverAuthority() -> String? {
    let c = run("/bin/sh", ["-c", "/usr/bin/codesign -dv --verbose=2 /Library/GPUBundles/NVMTLDriverXe.bundle 2>&1"]).out
    return c.split(separator: "\n").first { $0.hasPrefix("Authority=") }.map { String($0.dropFirst(10)) } }
func readSigning() -> Signing {
    let k = run("/usr/bin/kmutil", ["showloaded", "--list-only"]).out
    return signing(authority: driverAuthority(), amfiOff: amfiIsOff(currentArgs()), helpers: ["AMFIAnchor", "AMFIPass"].filter { k.contains($0) }, key: readKey())
}

// MARK: root

func shq(_ s: String) -> String { "'" + s.replacingOccurrences(of: "'", with: "'\\''") + "'" }
/// The signing script is tried on a throwaway copy first: if it failed in the middle of the install, the driver would be taken out.
private let signTest = """
    cp xgprobe "$D/sign-test"; /bin/bash "$ASSINA" "$D/sign-test" 2>&1 || { echo 'The signing script failed. Nothing was installed.'; exit 1; }
    codesign --verify --strict "$D/sign-test" 2>/dev/null && ! codesign -dv "$D/sign-test" 2>&1 | grep -q 'Signature=adhoc' || { echo 'The signing script did not sign. Nothing was installed.'; exit 1; }
    """
/// The package is checked again after it is copied to a folder only root can write, so nothing can change it between the check and the use.
func installScript(zip: String, release r: Release, signer: String?, temp: String = "/private/var/root", action: String = "instalar") -> String {
    """
    set -e; export PATH=/usr/bin:/bin:/usr/sbin:/sbin; umask 022
    D=$(mktemp -d \(shq(temp + "/xegfx-setup.XXXXXX"))); trap 'rm -rf "$D"' EXIT
    cp \(shq(zip)) "$D/p.zip"
    [ "$(shasum -a 256 "$D/p.zip" | cut -d' ' -f1)" = \(shq(r.sha)) ] || { echo 'package changed'; exit 1; }
    ditto -x -k "$D/p.zip" "$D/x"; cd "$D/x/XeGfx-\(r.version)"
    export SUDO_USER=\(shq(NSUserName()))
    \(signer.map { "export ASSINA=\(shq($0))\n" + signTest } ?? "export ADHOC=1")
    \(action == "mux" ? "" : "/bin/bash instalar.sh ensaio 2>&1; ")/bin/bash instalar.sh \(action) 2>&1
    """
}
let muxBackScript = "/bin/bash \(driverHome)/instalar.sh mux-voltar 2>&1", muxCopy = driverHome + "/nullmoth-antes"
let removeScript = "/bin/bash \(driverHome)/instalar.sh voltar 2>&1"
/// The two counts the driver's boot guards keep in NVRAM. "Off" here is the state that no longer retries by itself.
func keptOff(boot: UInt8, panel: UInt8) -> Bool { boot & 0x80 != 0 && boot & 0x7f != 0 || panel & 0x80 != 0 && panel & 0x7f >= 2 }
func driverKeptOff() -> Bool {
    let e = IORegistryEntryFromPath(kIOMainPortDefault, "IODeviceTree:/options"); guard e != 0 else { return false }; defer { IOObjectRelease(e) }
    func n(_ k: String) -> UInt8 { (IORegistryEntryCreateCFProperty(e, k as CFString, kCFAllocatorDefault, 0)?.takeRetainedValue() as? Data)?.first ?? 0 }
    return keptOff(boot: n("xegfx-boot-starts"), panel: n("xeintelfb-starts")) }
let turnOnScript = "/usr/sbin/nvram xegfx-boot-starts=%00 xeintelfb-starts=%00 2>&1"
/// macOS asks for the password; the app never sees it.
func asRoot(_ script: String, prompt: String) throws -> String {
    let p = Process(), o = Pipe(), e = Pipe()
    p.executableURL = URL(fileURLWithPath: "/usr/bin/osascript"); p.standardOutput = o; p.standardError = e
    p.arguments = ["-e", "on run a", "-e", "do shell script (item 1 of a) with prompt (item 2 of a) with administrator privileges without altering line endings", "-e", "end run", script, prompt]
    try p.run()
    let out = String(decoding: o.fileHandleForReading.readDataToEndOfFile(), as: UTF8.self), err = String(decoding: e.fileHandleForReading.readDataToEndOfFile(), as: UTF8.self)
    p.waitUntilExit()
    try? (out + err).write(to: supportFolder.appendingPathComponent("install.log"), atomically: true, encoding: .utf8)
    if err.contains("-128") { throw EFIError("Cancelado. Nada mudou.", "Cancelled. Nothing changed.") }
    guard p.terminationStatus == 0 else { let t = (out + err).split(separator: "\n").suffix(4).joined(separator: "\n"); throw EFIError("Falhou:\n" + t, "It failed:\n" + t) }
    return out
}

/// --install-script <XeGfx-version.zip> [--signer <script>] [--mux]: prints what the Install button would run as administrator, for a package that is not published yet.
func installScriptCommand(_ a: [String]) -> Int32 {
    guard let z = a.first, let d = FileManager.default.contents(atPath: z) else { print("--install-script <XeGfx-version.zip> [--signer <script>] [--mux]"); return 2 }
    let u = URL(fileURLWithPath: z), v = u.deletingPathExtension().lastPathComponent.replacingOccurrences(of: "XeGfx-", with: "")
    var s = a.firstIndex(of: "--signer").flatMap { $0 + 1 < a.count ? a[$0 + 1] : nil }; let how = readSigning()
    if s == nil { switch how { case .adHoc: break; case .appKey: s = keyHome + "/sign.sh"; default: print("signing: \(how): choose with --signer"); return 1 } }
    print("# signing: \(how), with \(s ?? "an ad hoc signature")\n" + installScript(zip: u.path, release: Release(version: v, url: u, size: d.count, sha: sha(d)), signer: s, action: a.contains("--mux") ? "mux" : "instalar")); return 0
}

/// --update: compares the versions and downloads the newest one. Installs nothing.
func updateCommand() -> Int32 {
    let g = DispatchSemaphore(value: 0); var code: Int32 = 0
    Task.detached {
        do { print("installed:", installedDriver()); print("signing:", readSigning())
            let r = try await latestRelease(); print("latest:", r.version, r.size, r.sha.prefix(12)); print("checked:", try await download(r).lastPathComponent)
        } catch { print("error:", (error as? EFIError)?.text.e ?? error.localizedDescription); code = 1 }
        g.signal() }
    g.wait(); return code
}
