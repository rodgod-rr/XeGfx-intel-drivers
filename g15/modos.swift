// modos: lista os modos da tela principal. modos 1600x900 [s]: usa o modo HiDPI "parece 1600x900" por s segundos (padrao 15) e volta.
// A troca vale so enquanto este programa roda: se ele morrer, o macOS repoe o modo anterior.
import CoreGraphics
import Foundation
let d = CGMainDisplayID(), args = CommandLine.arguments
let opts = [kCGDisplayShowDuplicateLowResolutionModes: kCFBooleanTrue] as CFDictionary
let modes = (CGDisplayCopyAllDisplayModes(d, opts) as? [CGDisplayMode]) ?? []
func txt(_ m: CGDisplayMode) -> String {
    "parece \(m.width)x\(m.height) pixels \(m.pixelWidth)x\(m.pixelHeight) \(Int(m.refreshRate.rounded())) Hz\(m.pixelWidth > m.width ? " HiDPI" : "")\(m.isUsableForDesktopGUI() ? "" : " (fora da lista)")"
}
guard let cur = CGDisplayCopyDisplayMode(d) else { print("sem modo atual"); exit(1) }
if args.count < 2 { print("agora: " + txt(cur)); Set(modes.map(txt)).sorted().forEach { print($0) }; exit(0) }
let p = args[1].split(separator: "x").compactMap { Int($0) }, secs = args.count > 2 ? Int(args[2]) ?? 15 : 15
let ok = modes.filter { p.count == 2 && $0.width == p[0] && $0.height == p[1] && $0.pixelWidth > $0.width }
guard let m = ok.first(where: { Int($0.refreshRate.rounded()) == Int(cur.refreshRate.rounded()) }) ?? ok.first else { print("nao ha modo HiDPI \(args[1])"); exit(1) }
func usa(_ m: CGDisplayMode) -> CGError {
    var c: CGDisplayConfigRef?; CGBeginDisplayConfiguration(&c)
    CGConfigureDisplayWithDisplayMode(c, d, m, nil); return CGCompleteDisplayConfiguration(c, .forAppOnly)
}
print("de: " + txt(cur)); let e = usa(m); print("para: \(txt(m)) -> erro \(e.rawValue)")
sleep(1); if let n = CGDisplayCopyDisplayMode(d) { print("agora: " + txt(n)) }
sleep(UInt32(max(1, secs - 1))); print("volta -> erro \(usa(cur).rawValue)")
