import SwiftUI

private struct Credit: Identifiable { var id: String, by: String, text: Loc, license: String, url: String }
private let credits = [
    Credit(id: "AMFIAnchor 0.1.2", by: "b00t0x", text: Loc("Faz o AMFI aceitar o driver assinado com a chave deste Mac, sem desligar a proteção do macOS.", "Lets AMFI accept the driver signed with this Mac's own key, without turning macOS's protection off."),
           license: "BSD-3-Clause", url: "https://github.com/b00t0x/AMFIAnchor"),
    Credit(id: "rcodesign 0.29.0", by: "Gregory Szorc (apple-platform-rs)", text: Loc("Assina o driver. Vai no app sem mudanças, só com a parte x86_64; o código-fonte está no link.", "Signs the driver. Included unmodified, x86_64 part only; its source is at the link."),
           license: "MPL-2.0", url: "https://github.com/indygreg/apple-platform-rs/tree/apple-codesign/0.29.0"),
    Credit(id: "NullMoth", by: "NullMoth Systems", text: Loc("O plugin do Metal, o acelerador e a kext de AGDC do driver vieram daqui.", "The driver's Metal plugin, accelerator and AGDC kext come from here."),
           license: "PolyForm Noncommercial 1.0.0", url: "https://github.com/nullmoth/nvidia-macos-driver"),
    Credit(id: "Lilu", by: "Acidanthera", text: Loc("A base do AMFIAnchor e do IntelHybridCores no kernel.", "What AMFIAnchor and IntelHybridCores stand on in the kernel."), license: "BSD-3-Clause", url: "https://github.com/acidanthera/Lilu"),
    Credit(id: "IntelHybridCores", by: "rodgod-rr", text: Loc("Núcleos P e E no macOS.", "P and E cores on macOS."), license: "MIT", url: "https://github.com/rodgod-rr/IntelHybridCores"),
    Credit(id: "Linux i915", by: "Intel Corporation", text: Loc("O driver da GPU e a lista de modelos deste app.", "The GPU driver itself and this app's list of models."), license: "MIT", url: "https://gitlab.freedesktop.org/drm/i915/kernel"),
]
struct CreditsView: View {
    var body: some View {
        ScrollView { VStack(alignment: .leading, spacing: 14) {
            Text(L("Este app existe graças a estes projetos", "This app exists thanks to these projects")).font(.title3.bold())
            ForEach(credits) { c in GroupBox {
                VStack(alignment: .leading, spacing: 3) {
                    HStack(alignment: .firstTextBaseline) { Text(c.id).bold(); Text(c.by).foregroundStyle(.secondary); Spacer(); Text(c.license).font(.callout).foregroundStyle(.secondary) }
                    Text(c.text.shown).font(.callout).fixedSize(horizontal: false, vertical: true)
                    Link(c.url.replacingOccurrences(of: "https://", with: ""), destination: URL(string: c.url)!).font(.callout)
                }.padding(6).frame(maxWidth: .infinity, alignment: .leading) } }
            HStack { Text(L("Os créditos completos do driver estão no README dele.", "The driver's full credits are in its README.")).font(.callout).foregroundStyle(.secondary); Spacer()
                Button(L("Ver as licenças", "Show the licences")) { if let u = Bundle.main.resourceURL { NSWorkspace.shared.open(u.appendingPathComponent("Licenses")) } } }
        }.padding(20) }
    }
}
