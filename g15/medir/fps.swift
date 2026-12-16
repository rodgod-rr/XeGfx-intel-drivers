// fps [cheia]: move um quadrado a 120 Hz por 10 s e mede o display link e os quadros entregues pelo XeGfx (0 noutros drivers)
import AppKit
import QuartzCore
func sc(_ n: String) -> Int64 { var v: Int64 = 0; var s = 8; sysctlbyname(n, &v, &s, nil, 0); return s == 4 ? v & 0xffffffff : v }
final class V: NSView {
  let b = CALayer(); var n = 0, t = [Double](); var link: CADisplayLink!
  func go() { wantsLayer = true; layer!.backgroundColor = NSColor.black.cgColor
    b.frame = CGRect(x: 0, y: 40, width: 120, height: 120); b.backgroundColor = NSColor.systemOrange.cgColor; layer!.addSublayer(b)
    link = displayLink(target: self, selector: #selector(tick)); link.preferredFrameRateRange = CAFrameRateRange(minimum: 120, maximum: 120, preferred: 120)
    link.add(to: .main, forMode: .common) }
  @objc func tick(_ l: CADisplayLink) { n += 1; t.append(l.timestamp); CATransaction.begin(); CATransaction.setDisableActions(true)
    b.position.x = CGFloat(n * 6 % Int(bounds.width)); CATransaction.commit() }
}
let a = NSApplication.shared; a.setActivationPolicy(.accessory)
let scr = NSScreen.main!
let w = NSWindow(contentRect: CommandLine.arguments.contains("cheia") ? scr.frame : NSRect(x: 300, y: 300, width: 700, height: 240), styleMask: [.borderless], backing: .buffered, defer: false)
w.level = .floating; let v = V(frame: w.contentRect(forFrameRect: w.frame)); w.contentView = v; w.orderFrontRegardless(); v.go()
var q0: Int64 = 0, n0 = 0, t0 = 0.0
DispatchQueue.main.asyncAfter(deadline: .now() + 2) { q0 = sc("debug.nvaccel_iop_ok"); n0 = v.n; t0 = CACurrentMediaTime() }
DispatchQueue.main.asyncAfter(deadline: .now() + 13) {
  let d = CACurrentMediaTime() - t0
  let iv = zip(v.t.dropFirst(), v.t).map { ($0 - $1) * 1000 }.sorted()
  print(String(format: "display link %.1f/s, quadros XeGfx %.1f/s, intervalo mediano %.2f ms, p95 %.2f ms", Double(v.n - n0) / d, Double(sc("debug.nvaccel_iop_ok") - q0) / d, iv[iv.count / 2], iv[iv.count * 95 / 100]))
  exit(0) }
a.run()
