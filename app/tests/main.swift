import Foundation
var bad = 0
func t(_ n: String, _ ok: Bool) { print(ok ? "ok   " : "FAIL ", n); if !ok { bad += 1 } }
func mac(_ gpu: String, _ cpu: String, hybrid: Bool) -> Machine {
    var m = Machine(); m.cpu.name = cpu; m.cpu.hybrid = hybrid
    var g = GPU(vendor: "8086", id: gpu); g.integrated = true; g.family = gpuFamilies[UInt16(gpu, radix: 16)!] ?? ""; m.gpus = [g]; return m }
func lv(_ m: Machine) -> [Level] { modules(m, kexts: []).map(\.level) }
t("G15", lv(mac("a78b", "13th Gen Intel(R) Core(TM) i5-13450HX", hybrid: true)) == [.recommended, .recommended])
t("issue 7 laptop", lv(mac("46a8", "12th Gen Intel(R) Core(TM) i5-1235U", hybrid: true)) == [.recommended, .experimental])
t("Tiger Lake: no hybrid cores", lv(mac("9a49", "11th Gen Intel(R) Core(TM) i7-1165G7", hybrid: false)) == [.reported, .unsupported])
t("issue 6 laptop: caution", lv(mac("46a6", "12th Gen Intel(R) Core(TM) i7-12700H", hybrid: true)) == [.caution, .experimental])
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
exit(bad == 0 ? 0 : 1)
