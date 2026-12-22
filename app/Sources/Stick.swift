import Foundation

/// Makes a rescue USB stick: a copy of the EFI this Mac starts from, plus the two rescue entries in the OpenCore menu.
/// The password is used only to read the internal disk's EFI partition, mounted read-only. The stick is written as the person,
/// never formatted, and an EFI folder already on it is kept under another name.

struct Stick: Identifiable, Hashable { var url: URL, name: String, size: Int64, free: Int64, hasEFI: Bool; var id: String { url.path } }
func sticks() -> [Stick] {
    let k: [URLResourceKey] = [.volumeNameKey, .volumeTotalCapacityKey, .volumeAvailableCapacityKey, .volumeIsReadOnlyKey]
    return (FileManager.default.mountedVolumeURLs(includingResourceValuesForKeys: k, options: []) ?? []).compactMap { u in
        guard let (type, device) = volumeOf(u.path), type == "msdos", !refusesVolume(type: type, bus: diskProtocol(device)),
              let v = try? u.resourceValues(forKeys: Set(k)), v.volumeIsReadOnly != true else { return nil }
        return Stick(url: u, name: v.volumeName ?? u.lastPathComponent, size: Int64(v.volumeTotalCapacity ?? 0), free: Int64(v.volumeAvailableCapacity ?? 0),
                     hasEFI: FileManager.default.fileExists(atPath: u.appendingPathComponent("EFI").path)) }
}
func volumeOf(_ path: String) -> (type: String, device: String)? {
    var s = statfs(); guard statfs(path, &s) == 0 else { return nil }
    return (withUnsafeBytes(of: s.f_fstypename) { String(decoding: $0.prefix { $0 != 0 }, as: UTF8.self) }, withUnsafeBytes(of: s.f_mntfromname) { String(decoding: $0.prefix { $0 != 0 }, as: UTF8.self) }) }

/// EFI partitions of the disks that are not USB, the disk with macOS first.
func internalEFIs() -> [String] {
    func info(_ a: String) -> [String: Any] { (try? PropertyListSerialization.propertyList(from: Data(run("/usr/sbin/diskutil", ["info", "-plist", a]).out.utf8), format: nil)) as? [String: Any] ?? [:] }
    func store(_ a: String) -> String? { (info(a)["APFSPhysicalStores"] as? [[String: Any]])?.first?["APFSPhysicalStore"] as? String }
    let store = store("/") ?? (info("/")["ParentWholeDisk"] as? String).flatMap { store($0) } ?? ""
    let disk = store.range(of: "^disk[0-9]+", options: .regularExpression).map { String(store[$0]) } ?? "-"
    var it: io_iterator_t = 0, r: [String] = []
    let match = IOServiceMatching("IOMedia") as NSMutableDictionary; match["Content"] = "C12A7328-F81F-11D2-BA4B-00A0C93EC93B"
    guard IOServiceGetMatchingServices(kIOMainPortDefault, match, &it) == KERN_SUCCESS else { return [] }; defer { IOObjectRelease(it) }
    while case let m = IOIteratorNext(it), m != 0 { defer { IOObjectRelease(m) }
        if let n = IORegistryEntryCreateCFProperty(m, "BSD Name" as CFString, kCFAllocatorDefault, 0)?.takeRetainedValue() as? String, let b = diskProtocol("/dev/" + n), !["USB", "Secure Digital", "Virtual Interface"].contains(b) { r.append(n) } }
    return r.sorted { ($0.hasPrefix(disk + "s") ? 0 : 1, $0) < ($1.hasPrefix(disk + "s") ? 0 : 1, $1) }
}
/// Root: copies EFI/BOOT and EFI/OC of the first partition that has OpenCore to `to`. It only reads the partitions.
func readEFIScript(_ parts: [String], to: String, uid: UInt32 = getuid(), gid: UInt32 = getgid()) -> String {
    """
    export PATH=/usr/bin:/bin:/usr/sbin:/sbin; umask 077; T=\(shq(to)); M=$(mktemp -d /private/tmp/xegfx-setup.XXXXXX) || exit 1
    for d in \(parts.filter { $0.range(of: "^disk[0-9]+(s[0-9]+)?$", options: .regularExpression) != nil }.joined(separator: " ")); do
      P=$(diskutil info -plist $d | plutil -extract MountPoint raw - 2>/dev/null) || P=; U=
      if [ -z "$P" ]; then mount_msdos -o rdonly,nobrowse /dev/$d "$M" 2>/dev/null || continue; P=$M; U=1; fi
      R=1; if [ -f "$P/EFI/OC/config.plist" ] && [ -f "$P/EFI/OC/OpenCore.efi" ] && [ -f "$P/EFI/BOOT/BOOTx64.efi" ]; then
        mkdir -p "$T/EFI" && cp -RX "$P/EFI/BOOT" "$P/EFI/OC" "$T/EFI/" && chown -R \(uid):\(gid) "$T/EFI"; R=$?; F=$d; fi
      [ -z "$U" ] || umount "$M" || diskutil unmount "$M" >/dev/null
      if [ -n "$F" ]; then rmdir "$M"; [ $R = 0 ] && echo "found $F"; exit $R; fi
    done
    rmdir "$M"; echo 'no OpenCore EFI found'; exit 1
    """
}

/// Files under a folder, by relative path. Finder's leftovers are not part of an EFI.
private func files(_ u: URL) throws -> [String: Data] {
    var r: [String: Data] = [:]
    for p in try FileManager.default.subpathsOfDirectory(atPath: u.path) where !p.split(separator: "/").contains(where: { $0.hasPrefix("._") || $0 == ".DS_Store" }) {
        var dir: ObjCBool = false; let f = u.appendingPathComponent(p)
        if FileManager.default.fileExists(atPath: f.path, isDirectory: &dir), !dir.boolValue { r[p] = try Data(contentsOf: f) } }
    return r }

/// Writes the copied EFI to the stick and adds the rescue entries. Returns the name the old EFI folder got.
@discardableResult func writeStick(from: URL, to v: URL, now: Date = Date()) throws -> String? {
    let f = FileManager.default, all = try files(from.appendingPathComponent("EFI"))
    guard let (type, device) = volumeOf(v.path), type == "msdos", !refusesVolume(type: type, bus: diskProtocol(device)) else { throw EFIError("Isto não é um pendrive FAT32.", "This is not a FAT32 USB stick.") }
    guard let boot = all.first(where: { $0.key.lowercased() == "boot/bootx64.efi" })?.value, boot.range(of: "OpenCore.efi".data(using: .utf16LittleEndian)!) != nil
    else { throw EFIError("O EFI/BOOT/BOOTx64.efi do disco não é o do OpenCore, e o pendrive não iniciaria.", "The disk's EFI/BOOT/BOOTx64.efi is not OpenCore's, and the stick would not start.") }
    let need = Int64(all.values.reduce(0) { $0 + $1.count + 32768 }), free = Int64((try? v.resourceValues(forKeys: [.volumeAvailableCapacityKey]))?.volumeAvailableCapacity ?? 0)
    guard free > need + 4 << 20 else { throw EFIError("Falta espaço no pendrive: são precisos \(need >> 20) MB.", "Not enough space on the stick: \(need >> 20) MB are needed.") }
    let efi = v.appendingPathComponent("EFI"); var old: String?
    if f.fileExists(atPath: efi.path) {
        let d = DateFormatter(); d.locale = Locale(identifier: "en_US_POSIX"); d.dateFormat = "yyyyMMdd-HHmmss"
        old = "EFI-old-" + d.string(from: now); try f.moveItem(at: efi, to: v.appendingPathComponent(old!)) }
    do {
        for (p, d) in all { let u = efi.appendingPathComponent(p); try f.createDirectory(at: u.deletingLastPathComponent(), withIntermediateDirectories: true); try d.write(to: u) }
        sync()
        guard try files(efi) == all else { throw EFIError("O que foi gravado não confere.", "What was written does not match.") }
        let e = try EFIFolder(v), o = EFIOptions(rescue: true)
        if e.changed { try e.undo() }                              // the disk's EFI came from a stick the app had prepared
        try e.apply(o, expected: try e.plan(o))
    } catch {
        if f.fileExists(atPath: efi.path) { try? f.removeItem(at: efi) }
        if let n = old { try? f.moveItem(at: v.appendingPathComponent(n), to: efi) }
        throw error }
    sync(); return old
}
/// --stick <folder with EFI> <volume>, for tests
func stickCommand(_ a: [String]) -> Int32 {
    guard a.count == 2 else { print("sticks:", sticks().map(\.name), "internal EFI partitions:", internalEFIs()); return 0 }
    do { print("ok, old EFI:", try writeStick(from: URL(fileURLWithPath: a[0]), to: URL(fileURLWithPath: a[1])) ?? "none"); return 0 } catch { print("error:", (error as? EFIError)?.text.e ?? error.localizedDescription); return 1 } }
