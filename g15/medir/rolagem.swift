// Rolagem no motor do Safari (WKWebView) com uma pagina fixa, sem rede e sem sudo: eventos de roda a 120 Hz, sempre iguais.
//   rolagem [segundos=10] [pixels por evento=24]
// Mostra quadros do XeGfx na tela, buracos, faltas da reserva de memoria, custo por envio e CPU do WindowServer.
// Compilar: swiftc -O g15/medir/rolagem.swift -o out/rolagem
import AppKit
import WebKit
func sc(_ n: String) -> Int64 { var v: Int64 = 0; var s = 8; return sysctlbyname(n, &v, &s, nil, 0) == 0 ? (s == 4 ? v & 0xffffffff : v) : 0 }
func txt(_ n: String) -> String { var s = 0; sysctlbyname(n, nil, &s, nil, 0); var b = [CChar](repeating: 0, count: s + 1); sysctlbyname(n, &b, &s, nil, 0); return String(cString: b) }
func campo(_ t: String, _ k: String, _ salto: Int) -> Double { let p = t.replacingOccurrences(of: "|", with: " ").split(separator: " ").map(String.init)
  guard let i = p.firstIndex(of: k), i + salto < p.count else { return 0 }; return Double(p[i + salto]) ?? 0 }
func roda(_ c: String, _ a: [String]) -> String { let p = Process(); p.executableURL = URL(fileURLWithPath: c); p.arguments = a; let o = Pipe(); p.standardOutput = o; try! p.run()
  return String(decoding: o.fileHandleForReading.readDataToEndOfFile(), as: UTF8.self).trimmingCharacters(in: .whitespacesAndNewlines) }
let ws = roda("/usr/bin/pgrep", ["-x", "WindowServer"]).split(separator: "\n").first.map(String.init) ?? "0"
func cpu() -> Double { roda("/bin/ps", ["-o", "time=", "-p", ws]).split(separator: ":").reduce(0) { $0 * 60 + (Double($1) ?? 0) } }
func foto() -> [Double] { let g = txt("debug.xegfx_pages"), e = txt("debug.xegfx_eb")
  return [campo(g, "pool_take", 2), campo(g, "pool_new", 2), campo(g, "pool_new", 4), campo(e, "calls", 1), campo(e, "bufs", 1), campo(e, "lookup", 2) + campo(e, "reloc", 2) + campo(e, "submit", 2), cpu()] }
let arg = CommandLine.arguments, N = arg.count > 1 ? Double(arg[1])! : 10, passo = arg.count > 2 ? Int32(arg[2])! : 24
nonisolated(unsafe) var q: [(Double, Int64, Double)] = []; let lk = NSLock()
let th = Thread { var u = sc("debug.xeaccel_iop_ok"); while true { let v = sc("debug.xeaccel_iop_ok")
  if v != u { let m = campo(txt("debug.xegfx_freq"), "act", 1); lk.withLock { q.append((CACurrentMediaTime(), v - u, m)) }; u = v }; usleep(400) } }
th.qualityOfService = .userInteractive; th.start()
let html = """
<html><head><style>body{margin:0;font:16px -apple-system;background:#f4f4f6}header{position:sticky;top:0;height:56px;background:#ffffffb0;backdrop-filter:blur(20px);z-index:2}
main{display:grid;grid-template-columns:repeat(3,1fr);gap:18px;padding:18px}article{background:#fff;border-radius:14px;box-shadow:0 4px 18px #0003;padding:14px}canvas{width:100%;border-radius:10px}</style></head>
<body><header></header><main id=m></main><script>
for(let i=0;i<600;i++){let a=document.createElement('article'),c=document.createElement('canvas');c.width=480;c.height=270;let g=c.getContext('2d'),l=g.createLinearGradient(0,0,480,270);
l.addColorStop(0,`hsl(${i*37%360} 80% 60%)`);l.addColorStop(1,`hsl(${i*61%360} 70% 30%)`);g.fillStyle=l;g.fillRect(0,0,480,270);for(let k=0;k<30;k++){g.fillStyle=`hsla(${(i+k)*23%360} 90% 70% / .5)`;g.fillRect(k*53%460,k*31%250,40,40)}
let im=new Image;im.src=c.toDataURL('image/jpeg',.8);im.style='width:100%;border-radius:10px';a.append(im);let p=document.createElement('p');p.textContent=('Cartao '+i+'. Texto de teste para medir a rolagem no G15. ').repeat(5);a.append(p);m.append(a)}
</script></body></html>
"""
setvbuf(stdout, nil, _IONBF, 0)
let app = NSApplication.shared; app.setActivationPolicy(.regular); app.finishLaunching()
let w = NSWindow(contentRect: NSScreen.main!.visibleFrame.insetBy(dx: 40, dy: 40), styleMask: [.titled], backing: .buffered, defer: false)
w.title = "Teste de rolagem (fecha sozinho)"; let v = WKWebView(frame: w.contentLayoutRect); w.contentView = v; w.makeKeyAndOrderFront(nil); app.activate(ignoringOtherApps: true)
v.loadHTMLString(html, baseURL: nil)
func espera(_ s: Double) { let f = Date().addingTimeInterval(s); while Date() < f { autoreleasepool { if let e = NSApp.nextEvent(matching: .any, until: min(f, Date().addingTimeInterval(0.004)), inMode: .default, dequeue: true) { NSApp.sendEvent(e) } } } }
espera(1); while v.isLoading { espera(0.1) }; espera(4)
let alt = NSScreen.screens[0].frame.height, meio = CGPoint(x: w.frame.midX, y: alt - w.frame.midY)
final class R: NSObject { var n = 0; @objc func tique(_ l: CADisplayLink) { n += 1
  // desce por 2/3 do tempo, sobe no resto: conteudo novo e depois conteudo ja visto
  let dy = Double(n) / 120 < N * 2 / 3 ? -passo : passo
  let e = CGEvent(scrollWheelEvent2Source: nil, units: .pixel, wheelCount: 1, wheel1: dy, wheel2: 0, wheel3: 0)!; e.location = meio
  if let ns = NSEvent(cgEvent: e) { v.scrollWheel(with: ns) } } }
let r = R(), link = v.displayLink(target: r, selector: #selector(R.tique)); link.preferredFrameRateRange = CAFrameRateRange(minimum: 120, maximum: 120, preferred: 120)
var topo = 0.0; let f0 = foto(), p0 = sc("debug.xeaccel_iop_xe_async_lost"), t0 = CACurrentMediaTime(); link.add(to: .main, forMode: .common)
espera(N * 2 / 3); v.evaluateJavaScript("scrollY") { x, _ in topo = (x as? Double) ?? -1 }; let tm = CACurrentMediaTime(); espera(N / 3)
let t1 = CACurrentMediaTime(); link.invalidate(); let f1 = foto(), d = zip(f1, f0).map(-)
func linha(_ nome: String, _ a: Double, _ b: Double) { let s = lk.withLock { q.filter { $0.0 >= a && $0.0 <= b } }; guard s.count > 2 else { print(nome, "sem quadros"); return }
  let iv = zip(s.dropFirst(), s).map { ($0.0 - $1.0) * 1000 }, o = iv.sorted()
  print(String(format: "%@ | %3.0f q/s | intervalo mediana %.1f, p95 %.1f, p99 %.1f, maior %.0f ms | buracos > 25 ms: %d, > 50 ms: %d | GPU %.0f MHz", nome.padding(toLength: 7, withPad: " ", startingAt: 0),
    Double(s.reduce(0) { $0 + $1.1 }) / (b - a), o[o.count / 2], o[Int(Double(o.count) * 0.95)], o[Int(Double(o.count) * 0.99)], o.last!, iv.filter { $0 > 25 }.count, iv.filter { $0 > 50 }.count, s.map(\.2).reduce(0, +) / Double(s.count))) }
linha("descer", t0, tm); linha("subir", tm, t1)
print(String(format: "rolou %.0f px com %d eventos | reserva: faltou em %.1f%% de %.0f pedidos, %.0f us por falta | %.0f envios/s, %.0f objetos e %.0f us por envio | WS %.0f%% | perdidos %lld", topo, r.n,
  d[1] / max(1, d[0] + d[1]) * 100, d[0] + d[1], d[2] / max(1, d[1]), d[3] / (t1 - t0), d[4] / max(1, d[3]), d[5] / max(1, d[3]), d[6] / (t1 - t0) * 100, sc("debug.xeaccel_iop_xe_async_lost") - p0))
