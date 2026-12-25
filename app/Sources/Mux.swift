import Foundation

// MARK: the display mux: what is there, what is missing, where the panel is. No window here, so the tests can use it.

enum MuxPlace: Equatable { case intel, nvidia, trying, changing }
struct MuxState: Equatable {
    var place = MuxPlace.intel
    /// The NVIDIA driver: 0 no picture, 1 shows the picture, 2 waits for the panel, 3 display asleep; nil: a NullMoth that cannot tell.
    var lit: Int?
    var hybrid = false, ready = false
}
/// From debug.xefb_mux_info and debug.nvrmfb_panel_lit; nil without the boot argument xegfxmux=1. Reading them wakes nothing.
func muxState(_ info: String?, lit: Int?) -> MuxState? {
    guard let i = info, !i.isEmpty else { return nil }
    var s = MuxState(); s.lit = lit
    s.place = i.hasPrefix("panel here, asked for here") ? .intel : i.hasPrefix("panel away, asked for the other GPU to stay") ? .nvidia : i.hasPrefix("panel away") ? .trying : .changing
    s.hybrid = i.contains("points to 1, firmware mode 3,") || i.contains("points to 1, firmware mode 4,"); s.ready = i.contains("handler 1")
    return s
}
func readMux() -> MuxState? { muxState(sys("debug.xefb_mux_info"), lit: sysInt("debug.nvrmfb_panel_lit")) }

/// What is still missing before the panel can be moved, in the order it is put right. Empty: it can.
/// The last two give the panel its light on the NVIDIA GPU; without them there is a picture nobody can see.
let muxArgs = ["xegfxmux=1", "nvfbmuxpanel=1", "nvrmmux=1", "nvrmacpibl=1"]
enum MuxNeed: Equatable { case bootArgs([String]), kexts, notHybrid, notReady, panelNotWaited, oldTool }
func muxNeeds(_ s: MuxState?, args: [String], tool: Bool) -> [MuxNeed] {
    var o: [MuxNeed] = []
    let a = muxArgs.filter { !args.contains($0) }
    if !a.isEmpty { o.append(.bootArgs(a)) }
    if !tool { o.append(.oldTool) }
    guard let s else { return o.isEmpty ? [.notReady] : o }   // nobody answers for the mux
    if s.place == .nvidia { return [] }
    if s.lit == nil { o.append(.kexts) } else if s.lit != 2 && a.isEmpty && s.place == .intel { o.append(.panelNotWaited) }
    if !s.hybrid && s.place == .intel { o.append(.notHybrid) }
    if !s.ready { o.append(.notReady) }
    return o
}
/// The tab is for a laptop with an Intel and an NVIDIA GPU, or for whoever has the boot argument.
func muxLaptop(_ m: Machine) -> Bool { readMux() != nil || m.intelGPU != nil && m.gpus.contains { $0.vendor == "10de" } && !services("AppleSmartBattery").isEmpty }

let muxTool = driverHome + "/xegfx-mux"
/// The command that comes with the driver, if it is one that lets this app ask the question.
func muxToolReady() -> Bool { (try? String(contentsOfFile: muxTool, encoding: .utf8))?.contains("XEGFX_MUX_ANSWER") == true }
/// The command itself keeps the way back: without "stay" in the file, or without this app, the panel returns by itself.
func muxScript(_ to: MuxPlace, answer: String?, tool: String = muxTool) -> String {
    "export SUDO_USER=\(shq(NSUserName())) XEGFX_MUX_LANG=\(pt ? "pt" : "en")\(answer.map { " XEGFX_MUX_ANSWER=" + shq($0) } ?? "")\n/bin/bash \(shq(tool)) \(to == .nvidia ? "nvidia" : "intel") 2>&1; echo \"code $?\"" }
/// Nobody answered (or the answer was to go back): the command brought the display home.
func muxUnanswered(_ out: String) -> Bool { out.split(separator: "\n").last == "code 2" }
/// The last line is the exit code: 0 done, 2 nobody answered, anything else failed for the reason in the line before.
func muxResult(_ out: String, to: MuxPlace) -> (ok: Bool, text: Loc) {
    var l = out.split(separator: "\n").map(String.init); let code = l.popLast().flatMap { $0.hasPrefix("code ") ? Int($0.dropFirst(5)) : nil }
    switch code {
    case 0: return (true, to == .nvidia ? Loc("A tela está na NVIDIA e fica nela até você desativar ou reiniciar.", "The panel is on the NVIDIA GPU, until you turn this off or restart.") : Loc("A tela está na Intel.", "The panel is on the Intel GPU."))
    case 2: return (true, Loc("Sem confirmação: a tela voltou para a Intel.", "Not confirmed: the panel went back to the Intel GPU."))
    default: let why = l.last { !$0.isEmpty } ?? ""; return (false, Loc("Não deu: \(why)", "It did not work: \(why)")) }
}
