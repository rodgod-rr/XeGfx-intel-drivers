// Ampliar/reduzir uma janela: quantos PASSOS o app da por segundo x quantos QUADROS chegam a tela. Sem sudo, ~20 s.
// Se passos = quadros, quem limita e o lado do app (AppKit + layout + desenho); se passos > quadros, e o WindowServer/GPU/entrega.
//   swiftc -O g15/medir/zoom-passos.swift -o out/zoom-passos && out/zoom-passos [voltas=3]
//   vazia = janela opaca sem conteudo; texto = NSTextView com 9 mil letras; fixo = o mesmo texto sem refazer as quebras de linha; ritmo = nos mesmos mudamos o tamanho a cada quadro da tela
import AppKit
import QuartzCore
func sc(_ n: String) -> Int64 { var v: Int64 = 0; var s = 8; return sysctlbyname(n, &v, &s, nil, 0) == 0 ? (s == 4 ? v & 0xffffffff : v) : 0 }
nonisolated(unsafe) var q: [(Double, Int64)] = []; let lk = NSLock()
let th = Thread { var u = sc("debug.xeaccel_iop_ok")
  while true { let v = sc("debug.xeaccel_iop_ok"); if v != u { let a = (CACurrentMediaTime(), v - u); lk.withLock { q.append(a) }; u = v }; usleep(300) } }
th.qualityOfService = .userInteractive; th.start()
let voltas = CommandLine.arguments.count > 1 ? Int(CommandLine.arguments[1])! : 3
let app = NSApplication.shared; app.setActivationPolicy(.regular)
func cpuFio() -> Double { Double(clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID)) / 1e6 }   // ms de CPU do fio principal
func cpuProc() -> Double { Double(clock_gettime_nsec_np(CLOCK_PROCESS_CPUTIME_ID)) / 1e6 }
func nucleo() -> Double { var u = rusage(); getrusage(RUSAGE_SELF, &u); return Double(u.ru_stime.tv_sec) * 1000 + Double(u.ru_stime.tv_usec) / 1000 }
final class D: NSObject, NSWindowDelegate { var p: [Double] = [], c0 = 0.0, c1 = 0.0, g0 = 0.0, g1 = 0.0, k0 = 0.0, k1 = 0.0
  func windowDidResize(_ n: Notification) { if p.isEmpty { c0 = cpuFio(); g0 = cpuProc(); k0 = nucleo() }; p.append(CACurrentMediaTime()); c1 = cpuFio(); g1 = cpuProc(); k1 = nucleo() } }
nonisolated(unsafe) var gasto: [String: [(Double, Double, Double, Double)]] = [:]   // por passo: ms total, CPU do fio principal, CPU do processo, kernel
final class Liso: NSView { override var isOpaque: Bool { true }; override func draw(_ r: NSRect) { NSColor.windowBackgroundColor.setFill(); r.fill() } }
func espera(_ s: Double) { RunLoop.main.run(until: Date().addingTimeInterval(s)) }
func med(_ v: [Double]) -> Double { let o = v.sorted(); return o.isEmpty ? 0 : o[o.count / 2] }
func janela(_ cena: String) -> (NSWindow, D) { let texto = cena != "vazia"
  let w = NSWindow(contentRect: NSRect(x: 350, y: 250, width: 900, height: 600), styleMask: [.titled, .closable, .miniaturizable, .resizable], backing: .buffered, defer: false)
  w.isReleasedWhenClosed = false; w.title = "Teste de animacao (fecha sozinho)"
  if texto { let t = NSTextView(frame: w.contentLayoutRect); t.string = String(repeating: "Texto de teste para a janela do G15. ", count: 250); t.autoresizingMask = [.width, .height]
    if cena == "fixo" { t.isHorizontallyResizable = false; t.textContainer!.widthTracksTextView = false; t.textContainer!.size = NSSize(width: 890, height: 1e7) }   // mesmo texto, sem refazer as linhas
    w.contentView = t } else { w.contentView = Liso() }
  let d = D(); w.delegate = d; w.makeKeyAndOrderFront(nil); app.activate(ignoringOtherApps: true); espera(1); return (w, d) }
func linha(_ nome: String, _ r: [(Int, Int, Double, Double, Double, Double)]) {
  func m(_ f: ((Int, Int, Double, Double, Double, Double)) -> Double) -> Double { r.map(f).reduce(0, +) / Double(max(1, r.count)) }
  print(String(format: "%@ passos do app %3.0f/s (intervalo mediano %4.1f ms) | quadros na tela %3.0f/s (mediano %4.1f, maior %3.0f ms) | animacao %.2f s", nome.padding(toLength: 16, withPad: " ", startingAt: 0),
    m { Double($0.0) / $0.5 }, m { $0.2 }, m { Double($0.1) / $0.5 }, m { $0.3 }, m { $0.4 }, m { $0.5 }))
  let g = gasto[nome] ?? [], k = Double(max(1, g.count)), t = g.reduce((0.0, 0.0, 0.0, 0.0)) { ($0.0 + $1.0, $0.1 + $1.1, $0.2 + $1.2, $0.3 + $1.3) }
  print(String(format: "                   por passo %.1f ms: CPU do fio principal %.1f, esperando %.1f | CPU do processo todo %.1f (kernel %.1f)", t.0 / k, t.1 / k, (t.0 - t.1) / k, t.2 / k, t.3 / k)) }
nonisolated(unsafe) var atual = ""
let onde: (@convention(c) (Int32) -> Void)? = dlsym(UnsafeMutableRawPointer(bitPattern: -2), "onde_espera").map { unsafeBitCast($0, to: (@convention(c) (Int32) -> Void).self) }   // onde-espera.dylib
let foco = ProcessInfo.processInfo.environment["FOCO"] ?? "texto ritmo"
func mede(_ d: D, _ f: () -> Void) -> (Int, Int, Double, Double, Double, Double) {
  d.p.removeAll(); lk.withLock { q.removeAll() }; if atual == foco { onde?(1) }; f(); onde?(0); espera(0.25)
  guard let a = d.p.first, let b = d.p.last, b > a else { return (0, 0, 0, 0, 0, 1) }
  let np = Double(d.p.count - 1); gasto[atual, default: []].append(((b - a) * 1000 / np, (d.c1 - d.c0) / np, (d.g1 - d.g0) / np, (d.k1 - d.k0) / np))
  let s = lk.withLock { q }.filter { $0.0 >= a && $0.0 <= b + 0.02 }
  if ProcessInfo.processInfo.environment["RITMO"] != nil { let hz = Double(NSScreen.main?.maximumFramesPerSecond ?? 60)   // quantos vblanks cada quadro ficou na tela
    var h = [Int](repeating: 0, count: 6); for (x, y) in zip(s.dropFirst(), s) { h[min(5, max(0, Int(((x.0 - y.0) * hz).rounded())))] += 1 }
    print("  \(atual): quadros que ficaram 1, 2, 3, 4, 5+ vblanks na tela: \(h[1]) \(h[2]) \(h[3]) \(h[4]) \(h[5]) | dois no mesmo vblank: \(h[0])") }
  return (d.p.count - 1, Int(s.reduce(0) { $0 + $1.1 }), med(zip(d.p.dropFirst(), d.p).map { ($0 - $1) * 1000 }), med(zip(s.dropFirst(), s).map { ($0.0 - $1.0) * 1000 }), zip(s.dropFirst(), s).map { ($0.0 - $1.0) * 1000 }.max() ?? 0, b - a) }
final class Ritmo: NSObject { var w: NSWindow, i = 0, n: Int, de: NSRect, ate: NSRect, l: CADisplayLink?; init(_ w: NSWindow, _ ate: NSRect, _ n: Int) { self.w = w; de = w.frame; self.ate = ate; self.n = n }
  @objc func passo(_ l: CADisplayLink) { i += 1; let k = CGFloat(i) / CGFloat(n), f = { (a: CGFloat, b: CGFloat) in (a + (b - a) * k).rounded() }
    w.setFrame(NSRect(x: f(de.minX, ate.minX), y: f(de.minY, ate.minY), width: f(de.width, ate.width), height: f(de.height, ate.height)), display: true); if i >= n { l.invalidate(); self.l = nil } }
  func roda() { l = w.displayLink(target: self, selector: #selector(passo(_:))); l?.preferredFrameRateRange = CAFrameRateRange(minimum: 60, maximum: 120, preferred: 120); l?.add(to: .main, forMode: .common); while l != nil { espera(0.005) } } }
print("tela a \(NSScreen.main?.maximumFramesPerSecond ?? 0) Hz")
let cena = ProcessInfo.processInfo.environment["CENA"]   // vazia, fixo ou texto: so essa
for n in ["vazia", "fixo", "texto"] where cena == nil || cena == n { let (w, d) = janela(n)
  var a: [(Int, Int, Double, Double, Double, Double)] = [], r = a, c = a
  for _ in 0..<voltas { atual = n + " ampliar"; a.append(mede(d) { w.zoom(nil) }); espera(0.3); atual = n + " reduzir"; r.append(mede(d) { w.zoom(nil) }); espera(0.3) }
  let peq = w.frame, gr = NSScreen.main!.visibleFrame
  for _ in 0..<voltas { atual = n + " ritmo"; c.append(mede(d) { Ritmo(w, gr, 60).roda() }); espera(0.2); w.setFrame(peq, display: true); espera(0.3) }
  linha(n + " ampliar", a); linha(n + " reduzir", r); linha(n + " ritmo", c); w.close(); espera(0.3) }
print("perdidos \(sc("debug.xeaccel_iop_xe_async_lost"))"); exit(0)
