import Foundation
import IOKit

/// This Mac's own signing key, for running the driver with AMFI on. The key is made here with the system's openssl, only root can read it
/// and it never leaves the Mac. AMFIAnchor (b00t0x) makes AMFI accept what it signs, once its public half is in the EFI as a codeless kext.
let engineKext = "AMFIAnchor.kext", anchorKext = "XeGfxSetupAnchor.kext", engineID = "org.b00t0x.AMFIAnchor", anchorID = "io.github.rodgod-rr.XeGfxSetupAnchor"
let keyHome = UserDefaults.standard.volatileDomain(forName: UserDefaults.argumentDomain)["keyHome"] as? String ?? "/Library/Application Support/XeGfx Setup Signing"   // -keyHome <folder>: for tests
let rcodesignSum = "21588902f0698182c21b14d9623c424eb32595f675ace5b31dc1c3f3b0223ec1"   // rcodesign 0.29.0, x86_64 part; build.sh checks it too

/// The certificate profile AMFIAnchor documents (Docs/Signing.md): RSA 4096/4096/2048 and the platform marker as a DER NULL.
private let profile = """
    [req]
    prompt = no
    distinguished_name = subject
    [root_ca]
    basicConstraints = critical,CA:TRUE
    subjectKeyIdentifier = hash
    authorityKeyIdentifier = keyid:always
    keyUsage = critical,keyCertSign,cRLSign
    [intermediate_ca]
    basicConstraints = critical,CA:TRUE,pathlen:0
    subjectKeyIdentifier = hash
    authorityKeyIdentifier = keyid:always
    keyUsage = critical,digitalSignature,keyCertSign,cRLSign
    extendedKeyUsage = critical,codeSigning
    1.2.840.113635.100.6.22 = DER:05:00
    [code_signing]
    basicConstraints = critical,CA:FALSE
    subjectKeyIdentifier = hash
    authorityKeyIdentifier = keyid:always
    keyUsage = critical,digitalSignature
    extendedKeyUsage = critical,codeSigning
    1.2.840.113635.100.6.22 = DER:05:00
    [subject]
    """
/// Signs its arguments in place. XeGfx's installer calls it as root, on copies.
private let signScript = """
    #!/bin/bash
    # Made by XeGfx Setup: signs the files given as arguments with this Mac's own key.
    export PATH=/usr/bin:/bin:/usr/sbin:/sbin; H=$(cd "$(dirname "$0")" && pwd); K=$H/private; L=$(mktemp); trap 'rm -f "$L"' EXIT
    [ $# -gt 0 ] || { echo "nothing to sign"; exit 2; }
    for f in "$@"; do
      "$H/rcodesign" sign -C /dev/null --timestamp-url none --pem-file "$K/leaf.key" --pem-file "$H/leaf.pem" --pem-file "$H/intermediate.pem" --pem-file "$H/root.pem" "$f" "$f" >"$L" 2>&1 \\
        && codesign --verify --strict "$f" 2>>"$L" && codesign -dv --verbose=2 "$f" 2>&1 | grep -q '^Authority=XeGfx Setup' || { echo "could not sign $f"; tail -3 "$L"; exit 1; }
    done
    """
/// Makes the key in a new folder and moves it into place only when the whole chain checks and a trial file was signed. An existing key is never replaced.
func makeKeyScript(tool: String, home: String = keyHome, tag: String = String(UInt32.random(in: 0...UInt32.max), radix: 16)) -> String {
    """
    set -e; export PATH=/usr/bin:/bin:/usr/sbin:/sbin; umask 022; H=\(shq(home))
    [ ! -e "$H" ] || { echo 'This Mac already has a key.'; exit 1; }
    D=$(mktemp -d "$H.XXXXXX"); trap 'rm -rf "$D"' EXIT; mkdir -m 700 "$D/private"; cd "$D"
    cp \(shq(tool)) rcodesign; [ "$(shasum -a 256 rcodesign | cut -d' ' -f1)" = \(rcodesignSum) ] || { echo 'the signing tool is not the expected one'; exit 1; }
    chmod 755 rcodesign
    for n in root:Root:4096 intermediate:Intermediate:4096 leaf:Software:2048; do
      IFS=: read -r f c b <<< "$n"; { cat <<'P'
    \(profile)
    P
      echo "CN = XeGfx Setup \(tag) $c"; } > private/$f.cnf
      openssl genpkey -algorithm RSA -pkeyopt rsa_keygen_bits:$b -out private/$f.key 2>/dev/null
      openssl req -new -sha256 -key private/$f.key -config private/$f.cnf -out private/$f.csr
    done
    openssl req -new -x509 -sha256 -days 3650 -key private/root.key -config private/root.cnf -extensions root_ca -out root.pem
    openssl x509 -req -sha256 -days 3650 -in private/intermediate.csr -CA root.pem -CAkey private/root.key -set_serial 2 -extfile private/intermediate.cnf -extensions intermediate_ca -out intermediate.pem 2>/dev/null
    openssl x509 -req -sha256 -days 3650 -in private/leaf.csr -CA intermediate.pem -CAkey private/intermediate.key -set_serial 3 -extfile private/leaf.cnf -extensions code_signing -out leaf.pem 2>/dev/null
    openssl verify -CAfile root.pem -untrusted intermediate.pem leaf.pem
    cat > sign.sh <<'S'
    \(signScript)
    S
    chmod 755 sign.sh "$D"; chmod 600 private/*; rm -f private/*.csr private/*.cnf
    cp rcodesign private/trial; /bin/bash sign.sh private/trial; rm -f private/trial
    mv "$D" "$H"; trap - EXIT; echo 'key ready'
    """
}

/// The public half: what goes into the EFI.
struct Anchor: Equatable { var spki: Data, skid: Data }
func readAnchor(_ home: String = keyHome) -> Anchor? {
    let c = shq(home + "/root.pem"), r = run("/bin/sh", ["-c", "openssl x509 -in \(c) -noout -text 2>/dev/null | grep -A1 'Subject Key Identifier' | tail -1; openssl x509 -in \(c) -pubkey -noout 2>/dev/null | openssl pkey -pubin -outform DER 2>/dev/null | base64"])
    let l = r.out.split(separator: "\n").map { $0.trimmingCharacters(in: .whitespaces) }
    guard l.count >= 2, let k = Data(base64Encoded: l.dropFirst().joined()) else { return nil }
    let id = Data(l[0].split(separator: ":").compactMap { UInt8($0, radix: 16) })
    return id.count == 20 && (64...1024).contains(k.count) ? Anchor(spki: k, skid: id) : nil }
/// The same codeless kext AMFIAnchor's tools/make_injector.py writes. The short version names the key, so an EFI with another key gets this one.
func writeAnchorKext(_ a: Anchor, in dir: URL) throws -> URL {
    let u = dir.appendingPathComponent(anchorKext, isDirectory: true), f = FileManager.default; if f.fileExists(atPath: u.path) { try f.removeItem(at: u) }
    let p: [String: Any] = ["CFBundleIdentifier": engineID, "IOClass": "AMFIAnchorProvider", "IOProviderClass": "IOResources", "IOResourceMatch": "IOKit", "IOMatchCategory": anchorID,
        "AMFIAnchorProviderID": anchorID, "AMFIAnchorConfig": ["SchemaVersion": 1, "Anchors": ["xegfx-setup": ["Enabled": true, "SPKI": a.spki, "SKID": a.skid] as [String: Any]]] as [String: Any]]
    let i: [String: Any] = ["CFBundleIdentifier": anchorID, "CFBundleName": "XeGfxSetupAnchor", "CFBundleVersion": "1.0.0", "CFBundleShortVersionString": "1.0.0-" + a.skid.prefix(4).map { String(format: "%02x", $0) }.joined(), "CFBundlePackageType": "KEXT",
        "OSBundleRequired": "Root", "OSBundleLibraries": [engineID: "0.1.0"], "IOKitPersonalities": [anchorID: p]]
    try f.createDirectory(at: u.appendingPathComponent("Contents"), withIntermediateDirectories: true)
    try PropertyListSerialization.data(fromPropertyList: i, format: .xml, options: 0).write(to: u.appendingPathComponent("Contents/Info.plist")); return u }

/// Is AMFIAnchor running on this boot, with exactly this key accepted?
func anchorAccepted(_ a: Anchor, engine: [[String: Any]], providers: [[String: Any]]) -> Bool {
    func n(_ d: [String: Any], _ k: String) -> Int { (d[k] as? NSNumber)?.intValue ?? -1 }
    guard engine.contains(where: { n($0, "InstallStatus") == 1 && n($0, "AnchorReady") == 1 }) else { return false }
    return providers.contains { p in
        let l = (p["AMFIAnchorConfig"] as? [String: Any])?["Anchors"] as? [String: Any] ?? [:]
        return p["AMFIAnchorProviderID"] as? String == anchorID && n(p, "AnchorRegistrationStatus") == 1 && n(p, "RejectedAnchorCount") == 0
            && l.values.contains { let d = $0 as? [String: Any]; return d?["SPKI"] as? Data == a.spki && d?["SKID"] as? Data == a.skid } } }

/// AMFIAnchor does not register its service, so it is found by walking the registry.
func registry(_ cls: String) -> [[String: Any]] {
    var it: io_iterator_t = 0; guard IORegistryCreateIterator(kIOMainPortDefault, kIOServicePlane, IOOptionBits(kIORegistryIterateRecursively), &it) == KERN_SUCCESS else { return [] }
    defer { IOObjectRelease(it) }; var r: [[String: Any]] = []
    while case let s = IOIteratorNext(it), s != 0 {
        if IOObjectConformsTo(s, cls) != 0 { var p: Unmanaged<CFMutableDictionary>?
            if IORegistryEntryCreateCFProperties(s, &p, kCFAllocatorDefault, 0) == 0, let d = p?.takeRetainedValue() as? [String: Any] { r.append(d) } }
        IOObjectRelease(s) }
    return r }

enum KeyState: Equatable { case none, made, accepted }
func readKey() -> KeyState { guard let a = readAnchor() else { return .none }
    return anchorAccepted(a, engine: registry("AMFIAnchor"), providers: services("AMFIAnchorProvider")) ? .accepted : .made }

/// The two kexts for the EFI. An AMFIAnchor already there stays, unless it is older than ours.
func anchorKexts(present: [String: Bundle1]) throws -> [Dropped] {
    guard let a = readAnchor() else { throw EFIError("Crie antes a chave deste Mac.", "Make this Mac's key first.") }
    try FileManager.default.createDirectory(at: supportFolder, withIntermediateDirectories: true)
    guard let mine = readKext(try writeAnchorKext(a, in: supportFolder)), let e = Bundle.main.resourceURL.flatMap({ readKext($0.appendingPathComponent(engineKext)) })
    else { throw EFIError("Falta o \(engineKext) dentro do app.", "\(engineKext) is missing inside the app.") }
    if let l = present["Lilu.kext"], isNewer("1.7.2", than: l.version) { throw EFIError("O AMFIAnchor precisa do Lilu 1.7.2 ou mais novo; esta EFI tem o \(l.version).", "AMFIAnchor needs Lilu 1.7.2 or newer; this EFI has \(l.version).") }
    if let h = present[engineKext], !isNewer(e.bundles[0].version, than: h.version) { return [Dropped(url: e.url, bundles: [h]), mine] }
    return [e, mine] }

/// May the AMFI boot argument go? Only when this key is accepted now, the installed driver carries it, and no other driver would be refused.
enum AMFIStep: Equatable { case notYet, blocked([String]), ready }
func amfiStep(_ k: KeyState, authority: String?, unsigned: [String]) -> AMFIStep {
    guard k == .accepted, authority?.hasPrefix("XeGfx Setup ") == true else { return .notYet }
    return unsigned.isEmpty ? .ready : .blocked(unsigned) }
/// Installed drivers with a file that has no certificate: another GPU's Metal plugin, for one.
func unsignedDrivers(_ dirs: [String] = ["/Library/GPUBundles", "/Library/Extensions"]) -> [String] {
    let r = run("/bin/sh", ["-c", """
        find \(dirs.map(shq).joined(separator: " ")) -type f 2>/dev/null | while IFS= read -r f; do case "$(file -b "$f")" in *Mach-O*) codesign -dv --verbose=2 "$f" 2>&1 | grep -q '^Authority=' || echo "$f";; esac; done
        """]).out
    var l: [String] = []
    for f in r.split(separator: "\n").map(String.init) { let d = dirs.first { f.hasPrefix($0 + "/") } ?? "", n = String(f.dropFirst(d.count + 1).split(separator: "/").first ?? ""); if !l.contains(n) { l.append(n) } }
    return l }
func readAMFIStep() -> AMFIStep { let k = readKey(); return k == .accepted ? amfiStep(k, authority: driverAuthority(), unsigned: unsignedDrivers()) : .notYet }

/// --key [--make]: says where the signature stands; --make makes the key, and macOS asks for the password.
func keyCommand(make: Bool) -> Int32 {
    if make { do { print(try asRoot(makeKeyScript(tool: Bundle.main.resourceURL!.appendingPathComponent("rcodesign").path), prompt: "XeGfx Setup: make this Mac's signing key"), terminator: "") }
        catch { print("error:", (error as? EFIError)?.text.e ?? error.localizedDescription); return 1 } }
    print("key:", readKey(), "| driver:", driverAuthority() ?? "no certificate", "| AMFI argument:", readAMFIStep()); return 0 }
