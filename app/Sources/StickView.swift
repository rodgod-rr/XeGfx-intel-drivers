import SwiftUI

struct StickBox: View {
    @State private var list = sticks()
    @State private var chosen = ""
    @State private var ask = false
    @State private var busy = false
    @State private var note = Loc("")
    @State private var failed = false
    @AppStorage("stickDate") private var stickDate = 0.0
    private var stick: Stick? { list.first { $0.id == chosen } }
    private func size(_ n: Int64) -> String { ByteCountFormatter.string(fromByteCount: n, countStyle: .file) }

    var body: some View {
        GroupBox(L("Pendrive de socorro", "Rescue USB stick")) {
            VStack(alignment: .leading, spacing: 8) {
                Text(L("Copia a EFI deste Mac para um pendrive e põe no menu do OpenCore as entradas para desligar e religar o driver. Serve se o Mac não subir.",
                       "Copies this Mac's EFI to a USB stick and adds entries to the OpenCore menu that turn the driver off and on again. For when the Mac does not start.")).font(.callout).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
                if list.isEmpty { Text(L("Conecte um pendrive FAT32. Outro formato: use o Utilitário de Disco, MS-DOS (FAT), o que apaga o pendrive.", "Connect a FAT32 USB stick. Another format: use Disk Utility, MS-DOS (FAT), which erases the stick.")).font(.callout) }
                else { HStack {
                    Picker(L("Pendrive", "Stick"), selection: $chosen) { Text(L("Escolha…", "Choose…")).tag(""); ForEach(list) { Text("\($0.name) · \(size($0.size))").tag($0.id) } }.frame(maxWidth: 320)
                    Spacer()
                    if busy { ProgressView().controlSize(.small) } else { Button(L("Criar pendrive de socorro…", "Create rescue stick…")) { ask = true }.disabled(stick == nil) } }.disabled(busy) }
                if !note.shown.isEmpty { Label(note.shown, systemImage: (failed ? Status.failure : .ok).icon).foregroundStyle((failed ? Status.failure : .ok).color).font(.callout).textSelection(.enabled).fixedSize(horizontal: false, vertical: true) }
            }.padding(6).frame(maxWidth: .infinity, alignment: .leading)
        }
        .onReceive(NotificationCenter.default.publisher(for: NSApplication.didBecomeActiveNotification)) { _ in reload() }
        .onReceive(NSWorkspace.shared.notificationCenter.publisher(for: NSWorkspace.didMountNotification)) { _ in reload() }
        .onReceive(NSWorkspace.shared.notificationCenter.publisher(for: NSWorkspace.didUnmountNotification)) { _ in reload() }
        .confirmationDialog(L("Gravar no pendrive \(stick?.name ?? "")?", "Write to the stick \(stick?.name ?? "")?"), isPresented: $ask) { Button(L("Criar", "Create"), action: create) } message: {
            Text((stick?.hasEFI == true ? L("A EFI que já está nele será guardada com outro nome. ", "The EFI already on it will be kept under another name. ") : "")
                 + L("O pendrive não é formatado. O macOS pede a senha só para ler a EFI do disco. O pendrive fica com os números de série deste Mac: não o empreste.",
                     "The stick is not formatted. macOS asks for the password only to read the disk's EFI. The stick will hold this Mac's serial numbers: do not lend it.")) }
    }
    private func reload() { if !busy { list = sticks(); if stick == nil { chosen = "" } } }
    private func create() { guard let s = stick else { return }
        let prompt = L("O XeGfx Setup vai ler a EFI do disco.", "XeGfx Setup will read the disk's EFI.")
        busy = true; note = Loc("")
        Task { @MainActor in
            do { let old = try await Task.detached { () throws -> String? in
                    let t = supportFolder.appendingPathComponent("efi-copy-\(UUID().uuidString)"), f = FileManager.default
                    try f.createDirectory(at: t, withIntermediateDirectories: true, attributes: [.posixPermissions: 0o700]); defer { try? f.removeItem(at: t) }
                    _ = try asRoot(readEFIScript(internalEFIs(), to: t.path), prompt: prompt)
                    return try writeStick(from: t, to: s.url) }.value
                failed = false; stickDate = Date().timeIntervalSince1970; let kept = old.map { Loc(" A EFI antiga ficou em \($0).", " The old EFI is in \($0).") } ?? Loc("")
                note = Loc("Pronto. Teste: reinicie, escolha o pendrive no menu de boot do computador e veja se o macOS sobe.", "Done. Test it: restart, choose the stick in the computer's boot menu, and see if macOS starts.") + kept
            } catch { failed = true; note = (error as? EFIError)?.text ?? Loc(error.localizedDescription) }
            busy = false; reload() } }
}
