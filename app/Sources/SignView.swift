import SwiftUI

/// Running the driver with AMFI on, one step at a time. Each step appears only when the one before is confirmed on this Mac.
struct SignBox: View {
    @Binding var key: KeyState
    @Binding var step: AMFIStep
    @State private var authority: String?
    @State private var other: String?          // a signature that is not the app's
    @State private var loaded = false
    @State private var busy = false
    @State private var ask = false
    @State private var note = Loc("")
    private var amfiOff: Bool { amfiIsOff(currentArgs()) }
    private var signed: Bool { authority?.hasPrefix("XeGfx Setup ") == true }

    var body: some View {
        GroupBox(L("Assinatura do driver, com o AMFI ligado", "Driver signature, with AMFI on")) {
            VStack(alignment: .leading, spacing: 8) {
                if let o = other, key == .none {
                    line(.ok, L("Este Mac já tem assinatura própria (\(o)). Não precisa desta parte.", "This Mac already has its own signature (\(o)). You do not need this part."))
                } else {
                    Text(L("Opcional. O AMFI é a proteção do macOS que confere assinaturas. Com uma chave só deste Mac, o driver funciona sem desligá-la.",
                           "Optional. AMFI is the macOS protection that checks signatures. With a key of this Mac's own, the driver works without turning it off.")).font(.callout).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
                    line(key == .none ? .info : .ok, L("1. Criar a chave deste Mac", "1. Make this Mac's key"))
                    line(key == .accepted ? .ok : .info, L("2. Pôr o AMFIAnchor na EFI de teste, abaixo, e iniciar por ela", "2. Put AMFIAnchor in the test EFI, below, and start from it"))
                    line(key == .accepted && signed ? .ok : .info, L("3. Instalar o driver de novo, já com a chave", "3. Install the driver again, now with the key"))
                    line(key == .accepted && signed && !amfiOff ? .ok : .info, L("4. Preparar a EFI de teste de novo, para o app tirar o amfi_get_out_of_my_way, e iniciar por ela", "4. Prepare the test EFI again, so that the app takes amfi_get_out_of_my_way out, and start from it"))
                    HStack {
                        if !note.shown.isEmpty { Text(note.shown).font(.callout).foregroundStyle(.orange).textSelection(.enabled).fixedSize(horizontal: false, vertical: true) }
                        Spacer()
                        if busy { ProgressView().controlSize(.small) } else if key == .none { Button(L("Criar a chave…", "Make the key…")) { ask = true }.disabled(!loaded) }
                    }
                }
            }.padding(6).frame(maxWidth: .infinity, alignment: .leading)
        }
        .onAppear(perform: read)
        .confirmationDialog(L("Criar a chave de assinatura deste Mac?", "Make this Mac's signing key?"), isPresented: $ask) { Button(L("Criar", "Make it"), action: make) } message: {
            Text(L("Ela fica em \(keyHome), só o administrador a lê, e nunca sai deste Mac. Nada mais muda agora.", "It stays in \(keyHome), only the administrator can read it, and it never leaves this Mac. Nothing else changes now.")) }
    }
    private func line(_ s: Status, _ t: String) -> some View { Label(t, systemImage: s == .info ? "circle" : s.icon).foregroundStyle(s == .ok ? Color.green : .primary).font(.callout).fixedSize(horizontal: false, vertical: true) }
    private func read() { Task { @MainActor in
        let (k, a, s) = await Task.detached { (readKey(), driverAuthority(), readSigning()) }.value
        key = k; authority = a; if case .own(let n) = s { other = n } else { other = nil }; loaded = true; step = await Task.detached { readAMFIStep() }.value } }
    private func make() {
        guard let t = Bundle.main.resourceURL?.appendingPathComponent("rcodesign").path else { return }
        let prompt = L("O XeGfx Setup vai criar a chave de assinatura deste Mac.", "XeGfx Setup will make this Mac's signing key."); busy = true; note = Loc("")
        Task { @MainActor in
            do { _ = try await Task.detached { try asRoot(makeKeyScript(tool: t), prompt: prompt) }.value } catch { note = (error as? EFIError)?.text ?? Loc(error.localizedDescription) }
            busy = false; read() } }
}
