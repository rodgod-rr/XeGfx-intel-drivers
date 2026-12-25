import Foundation
var bad = 0
func t(_ n: String, _ ok: Bool) { print(ok ? "ok   " : "FAIL ", n); if !ok { bad += 1 } }
func mac(_ gpu: String, _ cpu: String, hybrid: Bool) -> Machine {
    var m = Machine(); m.cpu.name = cpu; m.cpu.hybrid = hybrid
    var g = GPU(vendor: "8086", id: gpu); g.integrated = true; g.family = gpuFamilies[UInt16(gpu, radix: 16)!] ?? ""; m.gpus = [g]; return m }
func lv(_ m: Machine) -> [Level] { modules(m, kexts: []).map(\.level) }
t("G15", lv(mac("a78b", "13th Gen Intel(R) Core(TM) i5-13450HX", hybrid: true)) == [.recommended, .recommended])
t("issue 7 laptop", lv(mac("46a8", "12th Gen Intel(R) Core(TM) i5-1235U", hybrid: true)) == [.recommended, .reported])
t("Tiger Lake: no hybrid cores", lv(mac("9a49", "11th Gen Intel(R) Core(TM) i7-1165G7", hybrid: false)) == [.reported, .unsupported])
t("issue 6 laptop", lv(mac("46a6", "12th Gen Intel(R) Core(TM) i7-12700H", hybrid: true)) == [.reported, .experimental])
t("issue 16 laptop", lv(mac("a7a0", "13th Gen Intel(R) Core(TM) i9-13900H", hybrid: true)) == [.reported, .reported])
t("issue 14 laptop", lv(mac("46a3", "12th Gen Intel(R) Core(TM) i5-12450H", hybrid: true)) == [.reported, .reported])
t("i7-12700H is not the i7-12700F", lv(mac("46a6", "x i7-12700F", hybrid: true))[1] == .reported)
t("Comet Lake refused", lv(mac("9bc4", "Intel(R) Core(TM) i7-10750H CPU", hybrid: false)) == [.unsupported, .unsupported])
t("no Intel GPU", lv(Machine()) == [.unsupported, .unsupported])
let me = NSUserName(), sn = services("IOPlatformExpertDevice").first?["IOPlatformSerialNumber"] as? String ?? ""
let r = redact("/Users/\(me)/x \(me) \(sn) aa:bb:cc:dd:ee:ff 192.168.0.12 A1B2C3D4-1111-2222-3333-444455556666 a@b.com Lilu (1.7.3)")
t("personal data out", !r.contains(me) && (sn.isEmpty || !r.contains(sn)) && !r.contains("aa:bb") && !r.contains("192.168") && !r.contains("A1B2") && !r.contains("a@b"))
t("versions stay", r.contains("(1.7.3)"))
var d = Diagnosis(); d.checks = [Check(id: "x", title: Loc("Título", "Title"), status: .ok, detail: Loc("não", "no"))]
t("JSON in English, reads back", (try? JSONDecoder().decode(Diagnosis.self, from: machineJSON(d)))?.checks.first?.detail.p == "no")
t("a FAT volume is refused off USB", refusesVolume(type: "msdos", bus: "PCI-Express") && refusesVolume(type: "msdos", bus: "SATA") && refusesVolume(type: "msdos", bus: nil) && !refusesVolume(type: "msdos", bus: "USB") && !refusesVolume(type: "apfs", bus: "PCI-Express"))

func efi(_ kexts: [String], args: String, vault: String = "Optional") -> Data {
    let guid = "7C436110-AB2A-4BBB-A880-FE41995C9F82"
    let c: [String: Any] = ["Kernel": ["Add": kexts.map { ["BundlePath": $0, "Enabled": true] as [String: Any] }, "Block": [[String: Any]]()], "DeviceProperties": ["Add": [String: Any]()],
        "Misc": ["Security": ["Vault": vault, "ScanPolicy": 0] as [String: Any]], "NVRAM": ["Add": [guid: ["boot-args": args]], "Delete": [guid: [String]()]]]
    return try! PropertyListSerialization.data(fromPropertyList: c, format: .xml, options: 0) }
func list(_ d: Data) -> [String] { let r = try! PropertyListSerialization.propertyList(from: d, format: nil) as! [String: Any]
    return ((r["Kernel"] as! [String: Any])["Add"] as! [[String: Any]]).map { ($0["BundlePath"] as! String) + ($0["Enabled"] as! Bool ? "" : " off") } }
func fails(_ d: Data, _ o: EFIOptions) -> Bool { (try? planEFI(d, o, coresPresent: false)) == nil }
let both = EFIOptions(video: true, cores: true), base = efi(["Lilu.kext", "WhateverGreen.kext", "CpuTopologyRebuild.kext"], args: "keepsyms=1 -wegnoegpu")
let p1 = try! planEFI(base, both, coresPresent: false)
t("kexts: order and what is off", list(p1.config) == ["Lilu.kext", "IntelHybridCores.kext", "WhateverGreen.kext off", "CpuTopologyRebuild.kext off"] && p1.copyCores)
let p2 = try! planEFI(p1.config, both, coresPresent: true)
t("a second time changes nothing", p2.changes.isEmpty && !p2.copyCores)
t("nothing chosen, nothing changed", try! planEFI(base, EFIOptions(), coresPresent: false).changes.isEmpty)
t("ctrsmt=off keeps CpuTopologyRebuild", list(try! planEFI(efi(["Lilu.kext", "CpuTopologyRebuild.kext"], args: "ctrsmt=off"), EFIOptions(cores: true), coresPresent: true).config).last == "CpuTopologyRebuild.kext")
t("no Lilu, Vault or another file: refused", fails(efi(["VirtualSMC.kext"], args: ""), both) && fails(efi(["Lilu.kext"], args: "", vault: "Secure"), both) && fails(Data("x".utf8), both))
t("an argument replaces its old value only", setArg(["nvfb=1", "nvfbheads=4", "-nvoff"], "nvfb=0") == ["nvfbheads=4", "-nvoff", "nvfb=0"])
t("removing and keeping arguments", try! planEFI(base, EFIOptions(args: ["alcid=3"], remove: ["keepsyms=1"]), coresPresent: false).args == ["-wegnoegpu", "alcid=3"])
t("a required argument cannot be removed", try! planEFI(p1.config, EFIOptions(video: true, remove: ["xegfxboot=1"]), coresPresent: true).args.contains("xegfxboot=1"))
t("versions", readVersion("v0.1.7\n") == .release("0.1.7") && readVersion("v0.1.6-7-gd940e7d") == .build("v0.1.6-7-gd940e7d") && readVersion("v0.2.1-2\n") == .release("0.2.1-2") && readVersion("v0.2.1-2-3-gd940e7d") == .build("v0.2.1-2-3-gd940e7d") && isNewer("0.2.1-2", than: "0.2.1") && isNewer("0.2.2", than: "0.2.1-2") && isNewer("0.2.1-10", than: "0.2.1-2") && !isNewer("0.2.1", than: "0.2.1-2") && isNewer("0.1.10", than: "0.1.9") && !isNewer("0.1.6", than: "0.1.6"))
func rel(_ url: String, _ dig: String) -> Release? { try? parseRelease(try! JSONSerialization.data(withJSONObject: ["tag_name": "v0.1.6", "assets": [["name": "XeGfx-0.1.6.zip", "size": 1, "browser_download_url": url, "digest": dig]]])) }
let good = "https://github.com/rodgod-rr/XeGfx-intel-drivers/releases/download/v0.1.6/XeGfx-0.1.6.zip", dig = "sha256:" + String(repeating: "a", count: 64)
t("only this project's release, with its sum", rel(good, dig) != nil && rel(good, "") == nil && rel(good.replacingOccurrences(of: "rodgod-rr", with: "x"), dig) == nil && rel(good.replacingOccurrences(of: "https", with: "http"), dig) == nil)
t("signing: refused unless clear", signing(authority: nil, amfiOff: false, helpers: []) == .refused && signing(authority: nil, amfiOff: true, helpers: []) == .adHoc && signing(authority: "Own", amfiOff: true, helpers: ["AMFIPass"]) == .own("Own") && signing(authority: nil, amfiOff: false, helpers: ["AMFIPass", "AMFIAnchor"]) == .own("AMFIAnchor"))
// the root script, run as this user on a package whose instalar.sh only says how it was called
let tmp = NSTemporaryDirectory() + "xs it's \(getpid())", fm = FileManager.default; try! fm.createDirectory(atPath: tmp + "/XeGfx-9.9.9", withIntermediateDirectories: true); try! fm.createDirectory(atPath: tmp + "/root", withIntermediateDirectories: true)
try! "echo \"$1 ADHOC=$ADHOC ASSINA=$ASSINA\"; [ \"$1\" != \"$FAIL\" ]".write(toFile: tmp + "/XeGfx-9.9.9/instalar.sh", atomically: true, encoding: .utf8)
try! fm.copyItem(atPath: CommandLine.arguments[0], toPath: tmp + "/XeGfx-9.9.9/xgprobe")
_ = run("/usr/bin/ditto", ["-c", "-k", "--keepParent", tmp + "/XeGfx-9.9.9", tmp + "/p.zip"])
let sum = String(run("/usr/bin/shasum", ["-a", "256", tmp + "/p.zip"]).out.prefix(64)), fake = Release(version: "9.9.9", url: URL(string: good)!, size: 1, sha: sum)
func sh(_ r: Release, _ s: String?, _ pre: String = "") -> (code: Int32, out: String) { run("/bin/sh", ["-c", pre + installScript(zip: tmp + "/p.zip", release: r, signer: s, temp: tmp + "/root")]) }
t("script: rehearsal, then install, ad hoc", sh(fake, nil) == (0, "ensaio ADHOC=1 ASSINA=\ninstalar ADHOC=1 ASSINA=\n"))
func signer(_ body: String) -> String { let p = tmp + "/it's a signer.sh"; try! body.write(toFile: p, atomically: true, encoding: .utf8); return p }
t("script: own signer, path with a quote", { let g = signer("[ \"$SUDO_USER\" = \(NSUserName()) ] && cp /usr/bin/true \"$1\""), x = sh(fake, g); return x.code == 0 && x.out.hasSuffix("instalar ADHOC= ASSINA=\(g)\n") }())
for (n, b) in [("fails", "exit 2"), ("does nothing", ":"), ("signs ad hoc", "codesign -f -s - \"$1\"")] { t("script: a signer that \(n) stops it before anything", { let x = sh(fake, signer(b)); return x.code != 0 && !x.out.contains("ensaio") && !x.out.contains("instalar") }()) }
t("script: a failed rehearsal stops it", { let x = sh(fake, nil, "export FAIL=ensaio; "); return x.code != 0 && !x.out.contains("instalar") }())
t("script: another sum stops it", { let x = sh(Release(version: "9.9.9", url: fake.url, size: 1, sha: String(repeating: "0", count: 64)), nil); return x.code != 0 && x.out.contains("package changed") }())
// this Mac's own key, made in a throwaway folder as this user
let kh = tmp + "/key's home", tool = CommandLine.arguments[1]
func mk(_ tool: String) -> (code: Int32, out: String) { run("/bin/sh", ["-c", makeKeyScript(tool: tool, home: kh, tag: "test")]) }
t("key: another signing tool is refused, nothing left", mk("/usr/bin/true").code != 0 && !(try! fm.contentsOfDirectory(atPath: tmp)).contains { $0.hasPrefix("key's") })
t("key: made", { let x = mk(tool); if x.code != 0 { print(x.out) }; return x.code == 0 }())
let mode = { (p: String) in ((try? fm.attributesOfItem(atPath: kh + p))?[.posixPermissions] as? NSNumber)?.intValue }
t("key: only its owner reads it", mode("/private") == 0o700 && ["root", "intermediate", "leaf"].allSatisfy { mode("/private/\($0).key") == 0o600 } && Set((try? fm.contentsOfDirectory(atPath: kh + "/private")) ?? []) == ["root.key", "intermediate.key", "leaf.key"])
let before = try! Data(contentsOf: URL(fileURLWithPath: kh + "/root.pem"))
t("key: never replaced", mk(tool).code != 0 && (try! Data(contentsOf: URL(fileURLWithPath: kh + "/root.pem"))) == before)
t("key: signs a whole install", { let x = sh(fake, kh + "/sign.sh"); if x.code != 0 { print(x.out) }; return x.code == 0 && x.out.contains("instalar ADHOC= ASSINA=\(kh)/sign.sh") }())
t("key: a file that cannot be signed fails", run("/bin/bash", [kh + "/sign.sh", tmp + "/none"]).code != 0)
let an = readAnchor(kh)!, ku = try! writeAnchorKext(an, in: URL(fileURLWithPath: tmp)), kd = readKext(ku)!
t("anchor kext needs AMFIAnchor", kd.bundles[0].id == anchorID && kd.bundles[0].needs == [engineID] && kd.bundles[0].executable == "")
try! fm.copyItem(atPath: kh + "/root.pem", toPath: tmp + "/root-public.pem")
t("anchor kext: same key as AMFIAnchor's own tool", { let g = tmp + "/Ref.kext", x = run("/usr/bin/python3", ["-I", CommandLine.arguments[2], "--certificate", tmp + "/root-public.pem", "--bundle", g, "--bundle-id", "org.x.Ref", "--anchor-id", "ref"])
    func a(_ u: String) -> NSDictionary? { let p = NSDictionary(contentsOfFile: u + "/Contents/Info.plist"); return (((p?["IOKitPersonalities"] as? NSDictionary)?.allValues.first as? NSDictionary)?["AMFIAnchorConfig"] as? NSDictionary) }
    let r = (a(g)?["Anchors"] as? NSDictionary)?.allValues.first as? NSDictionary, m = (a(ku.path)?["Anchors"] as? NSDictionary)?.allValues.first as? NSDictionary
    return x.code == 0 && r != nil && r == m && a(g)?["SchemaVersion"] as? Int == a(ku.path)?["SchemaVersion"] as? Int }())
let eng: [[String: Any]] = [["InstallStatus": 1, "AnchorReady": 1]]
func prov(_ s: Data, _ st: Int = 1, _ rej: Int = 0) -> [[String: Any]] { [["AMFIAnchorProviderID": anchorID, "AnchorRegistrationStatus": st, "RejectedAnchorCount": rej, "AMFIAnchorConfig": ["Anchors": ["x": ["SPKI": s, "SKID": an.skid]]]]] }
t("key accepted only with a running engine and this very key", anchorAccepted(an, engine: eng, providers: prov(an.spki)) && !anchorAccepted(an, engine: [], providers: prov(an.spki)) && !anchorAccepted(an, engine: [["InstallStatus": 0, "AnchorReady": 1]], providers: prov(an.spki))
  && !anchorAccepted(an, engine: eng, providers: prov(Data([1]))) && !anchorAccepted(an, engine: eng, providers: prov(an.spki, 0)) && !anchorAccepted(an, engine: eng, providers: prov(an.spki, 1, 1)))
let mine = "XeGfx Setup test Software"
t("AMFI argument goes only at the end", amfiStep(.made, authority: mine, unsigned: []) == .notYet && amfiStep(.accepted, authority: nil, unsigned: []) == .notYet && amfiStep(.accepted, authority: "Other", unsigned: []) == .notYet
  && amfiStep(.accepted, authority: mine, unsigned: ["NVMTLDriver.bundle"]) == .blocked(["NVMTLDriver.bundle"]) && amfiStep(.accepted, authority: mine, unsigned: []) == .ready)
t("signing with the app's key", signing(authority: nil, amfiOff: true, helpers: ["AMFIAnchor"], key: .accepted) == .appKey && signing(authority: nil, amfiOff: true, helpers: [], key: .made) == .adHoc && signing(authority: mine, amfiOff: false, helpers: ["AMFIAnchor"], key: .made) == .refused
  && signing(authority: mine, amfiOff: true, helpers: [], key: .made) == .appKey && signing(authority: "G15", amfiOff: false, helpers: ["AMFIAnchor"], key: .none) == .own("G15") && signing(authority: "G15", amfiOff: false, helpers: ["AMFIAnchor"], key: .accepted) == .own("G15"))
// a plain EFI: Lilu only and AMFI off. AMFIAnchor.kext is beside this test; run with -keyHome <a test key>
let oc = tmp + "/usb/EFI/OC"; try! fm.createDirectory(atPath: oc + "/Kexts/Lilu.kext/Contents/MacOS", withIntermediateDirectories: true)
func lilu(_ v: String) { try! (["CFBundleIdentifier": "as.vit9696.Lilu", "CFBundleExecutable": "Lilu", "CFBundleShortVersionString": v] as NSDictionary).write(to: URL(fileURLWithPath: oc + "/Kexts/Lilu.kext/Contents/Info.plist")) }
lilu("1.7.2"); fm.createFile(atPath: oc + "/Kexts/Lilu.kext/Contents/MacOS/Lilu", contents: Data()); fm.createFile(atPath: oc + "/OpenCore.efi", contents: Data())
try! efi(["Lilu.kext", "VirtualSMC.kext"], args: "amfi_get_out_of_my_way=1 keepsyms=1").write(to: URL(fileURLWithPath: oc + "/config.plist"))
let usb = try! EFIFolder(URL(fileURLWithPath: tmp + "/usb")), a1 = try! usb.plan(EFIOptions(anchor: true))
t("EFI: AMFIAnchor and the key go right after Lilu's users, AMFI stays off", list(a1.config).filter { !$0.hasPrefix("Virtual") } == ["Lilu.kext", engineKext, anchorKext] && a1.args.contains("amfi_get_out_of_my_way=1"))
t("EFI: taking the AMFI argument out too early is refused", (try? usb.plan(EFIOptions(remove: ["amfi_get_out_of_my_way=1"], anchor: true))) == nil && (try? usb.plan(EFIOptions(remove: ["amfi_get_out_of_my_way=1"], anchor: true, amfi: .blocked(["x"])))) == nil)
try? fm.removeItem(at: supportFolder.appendingPathComponent(anchorKext))   // as on a Mac that never used this: the preview and the change must agree
let last = EFIOptions(args: ["amfi_get_out_of_my_way=1"], anchor: true, amfi: .ready), a2 = try! usb.plan(last)
t("EFI: at the end the app takes the AMFI argument out by itself", a2.args == ["keepsyms=1"])
try! usb.apply(last, expected: a2)
t("EFI: written", usb.bootArgs == ["keepsyms=1"] && fm.fileExists(atPath: oc + "/Kexts/\(engineKext)/Contents/MacOS/AMFIAnchor") && readKextFolder(URL(fileURLWithPath: oc + "/Kexts")).good.count == 3)
try! usb.undo(); t("EFI: undone", usb.bootArgs.count == 2 && (try! fm.contentsOfDirectory(atPath: oc + "/Kexts")) == ["Lilu.kext"])
// an older IntelHybridCores on the stick gives way to the one beside this test, and comes back
let hc = oc + "/Kexts/" + coresKext, ours = readBundle(URL(fileURLWithPath: coresKext), path: coresKext)!.version
func version(_ p: String) -> String { readBundle(URL(fileURLWithPath: p), path: coresKext)?.version ?? "none" }
func stick(_ v: String) { try? fm.removeItem(atPath: hc); try! fm.createDirectory(atPath: hc + "/Contents/MacOS", withIntermediateDirectories: true); fm.createFile(atPath: hc + "/Contents/MacOS/IntelHybridCores", contents: Data("old".utf8))
    try! (["CFBundleIdentifier": "io.github.rodgod-rr.IntelHybridCores", "CFBundleExecutable": "IntelHybridCores", "CFBundleShortVersionString": v] as NSDictionary).write(to: URL(fileURLWithPath: hc + "/Contents/Info.plist")) }
try! efi(["Lilu.kext", coresKext], args: "").write(to: URL(fileURLWithPath: oc + "/config.plist"))
stick("0.5.1"); let c1 = try! usb.plan(EFIOptions(cores: true)); t("cores: 0.5.2 in the app, 0.5.1 replaced", ours == "0.5.2" && c1.copyCores && c1.changes.count == 1)
try! usb.apply(EFIOptions(cores: true), expected: c1); t("cores: written", version(hc) == ours && fm.contents(atPath: hc + "/Contents/MacOS/IntelHybridCores") == fm.contents(atPath: coresKext + "/Contents/MacOS/IntelHybridCores"))
try! usb.undo(); t("cores: the old one is back", version(hc) == "0.5.1" && fm.contents(atPath: hc + "/Contents/MacOS/IntelHybridCores") == Data("old".utf8) && !fm.fileExists(atPath: oc + "/xegfx-setup-old-kexts"))
for v in [ours, "0.5.10", "0.6.0"] { stick(v); t("cores: \(v) stays", (try! usb.plan(EFIOptions(cores: true))).changes.isEmpty) }
try! fm.removeItem(atPath: hc); let c2 = try! usb.plan(EFIOptions(cores: true)); try! usb.apply(EFIOptions(cores: true), expected: c2); t("cores: copied when missing", version(hc) == ours); try! usb.undo(); t("cores: and taken out", !fm.fileExists(atPath: hc))
let kinds = { (s: String?) in (0..<16).map(coreKinds(s)).joined(separator: ",") }
t("cores: kinds", kinds("state 1 mode 2 auto P 0xff E 0xf00 LPE 0xf000 off tab") == "P,P,P,P,P,P,P,P,E,E,E,E,LP,LP,LP,LP" && kinds("mode 2 P 0xfff E 0xf000 bg E/P") == "P,P,P,P,P,P,P,P,P,P,P,P,E,E,E,E" && kinds(nil) == String(repeating: ",", count: 15))
lilu("1.6.8"); t("EFI: an old Lilu is refused", (try? usb.plan(EFIOptions(anchor: true))) == nil)
try! fm.createDirectory(atPath: tmp + "/gpu/a.bundle", withIntermediateDirectories: true); try! fm.copyItem(atPath: CommandLine.arguments[0], toPath: tmp + "/gpu/a.bundle/x"); try! fm.copyItem(atPath: tool, toPath: tmp + "/gpu/signed"); try! "x".write(toFile: tmp + "/gpu/text", atomically: true, encoding: .utf8)
t("a driver without a certificate is named", unsignedDrivers([tmp + "/gpu"]) == ["a.bundle"])
t("script: leaves nothing behind", (try! fm.contentsOfDirectory(atPath: tmp + "/root")).isEmpty); try? fm.removeItem(atPath: tmp)
t("installed binary has an identity", installedDriver() == .none || machOUUID(fm.contents(atPath: "/Library/Extensions/XeGfx.kext/Contents/MacOS/XeGfx")!) != nil)
func kx(_ n: String, _ id: String, needs: [String] = [], v: String = "1", plugins: [Bundle1] = []) -> Dropped { Dropped(url: URL(fileURLWithPath: "/x/" + n), bundles: [Bundle1(path: n, id: id, version: v, executable: "Contents/MacOS/x", needs: needs)] + plugins) }
func pres(_ k: [Dropped]) -> [String: Bundle1] { Dictionary(uniqueKeysWithValues: k.flatMap(\.bundles).map { ($0.path, $0) }) }
func order(_ e: [String], _ there: [Dropped], _ add: [Dropped]) -> [String]? { (try? planEFI(efi(e, args: ""), EFIOptions(kexts: add), coresPresent: false, present: pres(there))).map { list($0.config) } }
let lilu = kx("Lilu.kext", "lilu"), nvme = kx("NVMeFix.kext", "nvme", needs: ["lilu"]), i2c = kx("I2C.kext", "i2c", needs: ["gpio"], plugins: [Bundle1(path: "I2C.kext/Contents/PlugIns/GPIO.kext", id: "gpio", version: "1", executable: "", needs: [])]), hid = kx("AHID.kext", "hid", needs: ["i2c"])
t("kexts: needed ones first, plugins too", order([], [], [hid, i2c, nvme, lilu]) == ["I2C.kext/Contents/PlugIns/GPIO.kext", "I2C.kext", "AHID.kext", "Lilu.kext", "NVMeFix.kext"])
t("kexts: before one already there that needs it", order(["A.kext", "NVMeFix.kext"], [kx("A.kext", "a"), nvme], [lilu]) == ["A.kext", "Lilu.kext", "NVMeFix.kext"])
t("kexts: a missing one is refused", order(["A.kext"], [kx("A.kext", "a")], [nvme]) == nil)
t("kexts: a circle is refused", order([], [], [kx("X.kext", "x", needs: ["y"]), kx("Y.kext", "y", needs: ["x"])]) == nil)
t("kexts: the same identifier is not loaded twice", order(["A.kext"], [kx("A.kext", "a")], [kx("B.kext", "a")]) == ["A.kext"])
t("kexts: a new version keeps its place", order(["Lilu.kext", "NVMeFix.kext"], [lilu, nvme], [kx("Lilu.kext", "lilu", v: "2")]) == ["Lilu.kext", "NVMeFix.kext"] && (try! planEFI(efi(["Lilu.kext"], args: ""), EFIOptions(kexts: [kx("Lilu.kext", "lilu", v: "2")]), coresPresent: false, present: pres([lilu]))).kexts.count == 1)
t("kexts: WhateverGreen stays out with XeGfx", (try! planEFI(efi(["Lilu.kext"], args: ""), EFIOptions(video: true, kexts: [kx("WhateverGreen.kext", "weg", needs: ["lilu"])]), coresPresent: false, present: pres([lilu]))).kexts.isEmpty)
let withMisc: Data = { let r = try! PropertyListSerialization.propertyList(from: efi(["Lilu.kext"], args: "a=1"), options: .mutableContainersAndLeaves, format: nil) as! NSMutableDictionary
    r["Misc"] = NSMutableDictionary(dictionary: ["Boot": NSMutableDictionary(dictionary: ["ShowPicker": false])]); return try! PropertyListSerialization.data(fromPropertyList: r, format: .xml, options: 0) }()
let rp = try! planEFI(withMisc, EFIOptions(rescue: true), coresPresent: false), rr = try! PropertyListSerialization.propertyList(from: rp.config, format: nil) as! NSDictionary
t("rescue: two entries, menu shown, nothing else", (rr.value(forKeyPath: "Misc.Tools.Arguments") as? [String]) == ["off", "on"] && rr.value(forKeyPath: "Misc.Boot.ShowPicker") as? Bool == true && rp.args == ["a=1"] && rp.copyRescue)
t("rescue: a second time changes nothing", (try! planEFI(rp.config, EFIOptions(rescue: true), coresPresent: false, rescuePresent: true)).changes.isEmpty)
t("driver kept off", keptOff(boot: 0x81, panel: 0x82) && keptOff(boot: 0, panel: 0x82) && !keptOff(boot: 0x80, panel: 0) && !keptOff(boot: 0, panel: 0x81) && !keptOff(boot: 1, panel: 1))
// the mux
let muxHere = "panel here, asked for here, error 0 | told 0, asked 6, online 1, handler 1 | switch X, points to 1, firmware mode 3, moved 0"
let muxAway = "panel away, asked for the other GPU, error 0 | handler 1 | switch X, points to 2, firmware mode 3, moved 1"
t("mux: where the panel is", muxState(muxHere, lit: 2)?.place == .intel && muxState(muxAway, lit: 1)?.place == .trying && muxState(muxAway.replacingOccurrences(of: "GPU,", with: "GPU to stay,"), lit: 1)?.place == .nvidia && muxState("panel going", lit: 0)?.place == .changing && muxState(nil, lit: 2) == nil && muxState("", lit: 2) == nil)
t("mux: ready", muxNeeds(muxState(muxHere, lit: 2), args: muxArgs + ["x=1"], tool: true).isEmpty)
t("mux: nothing asked with the panel there", muxNeeds(muxState(muxAway.replacingOccurrences(of: "GPU,", with: "GPU to stay,"), lit: 1), args: [], tool: false).isEmpty)
t("mux: boot arguments missing", muxNeeds(nil, args: ["xegfxmux=10"], tool: true) == [.bootArgs(muxArgs)] && muxNeeds(muxState(muxHere, lit: 0), args: ["xegfxmux=1", "nvrmmux=1", "nvrmacpibl=1"], tool: true) == [.bootArgs(["nvfbmuxpanel=1"])])
t("mux: NullMoth without the panel", muxNeeds(muxState(muxHere, lit: nil), args: muxArgs, tool: true) == [.kexts])
t("mux: not waiting, no mux, old command", muxNeeds(muxState(muxHere, lit: 0), args: muxArgs, tool: true) == [.panelNotWaited] && muxNeeds(muxState(muxHere.replacingOccurrences(of: "mode 3", with: "mode 1"), lit: 2), args: muxArgs, tool: true) == [.notHybrid] && muxNeeds(muxState(muxHere, lit: 2), args: muxArgs, tool: false) == [.oldTool])
let mt = NSTemporaryDirectory() + "mux test '\(getpid())"; try! "#!/bin/bash\necho \"$1 $XEGFX_MUX_LANG $(cat \"$XEGFX_MUX_ANSWER\" 2>/dev/null)\"; exit ${MUXCODE:-0}\n".write(toFile: mt, atomically: true, encoding: .utf8); try! "stay".write(toFile: mt + ".a", atomically: true, encoding: .utf8)
let mo = run("/bin/sh", ["-c", muxScript(.nvidia, answer: mt + ".a", tool: mt)]).out, mi = run("/bin/sh", ["-c", "export MUXCODE=2; " + muxScript(.intel, answer: nil, tool: mt)]).out
t("mux: the script", mo == "nvidia \(pt ? "pt" : "en") stay\ncode 0\n" && mi.hasPrefix("intel ") && mi.hasSuffix("code 2\n"))
t("mux: the answer in words", muxResult(mo, to: .nvidia).ok && muxResult(mi, to: .nvidia).text.e.hasPrefix("Not confirmed") && !muxResult("why\ncode 1\n", to: .nvidia).ok && muxResult("why\ncode 1\n", to: .nvidia).text.e.hasSuffix("why") && !muxResult("", to: .intel).ok)
let is1 = Release(version: "9.9.9", url: URL(string: "https://x")!, size: 1, sha: "0"), im = installScript(zip: "/x.zip", release: is1, signer: nil, action: "mux"), ii = installScript(zip: "/x.zip", release: is1, signer: nil)
t("mux: the kexts' script", im.contains("instalar.sh mux 2>&1") && !im.contains("ensaio") && ii.contains("instalar.sh ensaio 2>&1; /bin/bash instalar.sh instalar 2>&1"))
t("mux: nobody answered", muxUnanswered("x\n\nNo answer\ncode 2\n") && !muxUnanswered("x\ncode 0\n") && !muxUnanswered(""))
for f in [mt, mt + ".a"] { try? fm.removeItem(atPath: f) }
exit(bad == 0 ? 0 : 1)
