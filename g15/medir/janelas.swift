// janelas [repeticoes=5]: minimiza, restaura, amplia e reduz uma janela e mede os quadros que o XeGfx pos na tela em cada animacao
import AppKit
func sc(_ n: String) -> Int64 { var v: Int64 = 0; var s = 8; return sysctlbyname(n, &v, &s, nil, 0) == 0 ? (s == 4 ? v & 0xffffffff : v) : 0 }
func txt(_ n: String) -> String { var s = 0; sysctlbyname(n, nil, &s, nil, 0); var b = [CChar](repeating: 0, count: s + 1); sysctlbyname(n, &b, &s, nil, 0); return String(cString: b) }
func eb() -> [String: Int64] { // "calls N bufs N binds N | setup us N max ..."
  var d: [String: Int64] = [:]; let p = txt("debug.xegfx_eb").replacingOccurrences(of: "|", with: " ").split(separator: " ").map(String.init)
  for i in p.indices.dropLast() { if let v = Int64(p[i + 1]) { if p[i] == "us", i > 0 { d[p[i - 1]] = v } else if ["calls", "bufs", "binds"].contains(p[i]) { d[p[i]] = v } } }; return d }
func wsCPU() -> Double { let p = Process(); p.executableURL = URL(fileURLWithPath: "/bin/sh"); p.arguments = ["-c", "ps -o time= -p $(pgrep -x WindowServer)"]
  let o = Pipe(); p.standardOutput = o; try! p.run(); let t = String(decoding: o.fileHandleForReading.readDataToEndOfFile(), as: UTF8.self).trimmingCharacters(in: .whitespacesAndNewlines).split(separator: ":"); return Double(t[0])! * 60 + Double(t[1])! }
nonisolated(unsafe) var q: [(Double, Int64, Int64, Int64)] = []; nonisolated(unsafe) var viva = true; let lk = NSLock()
let th = Thread { var u = sc("debug.nvaccel_iop_ok")
  while viva { let v = sc("debug.nvaccel_iop_ok"); if v != u { let a = (CACurrentMediaTime(), v - u, sc("debug.nvaccel_iop_copy_us"), sc("debug.nvaccel_iop_vbl_wait_us")); lk.withLock { q.append(a) }; u = v }; usleep(400) } }
th.qualityOfService = .userInteractive; th.start()
let rep = CommandLine.arguments.count > 1 ? Int(CommandLine.arguments[1])! : 5
let app = NSApplication.shared; app.setActivationPolicy(.regular)
let w = NSWindow(contentRect: NSRect(x: 350, y: 250, width: 900, height: 600), styleMask: [.titled, .closable, .miniaturizable, .resizable], backing: .buffered, defer: false)
w.title = "Teste de animacao (fecha sozinho)"; let tv = NSTextView(frame: w.contentLayoutRect); tv.string = String(repeating: "Texto de teste para a janela do G15. ", count: 250); tv.autoresizingMask = [.width, .height]; w.contentView = tv
w.makeKeyAndOrderFront(nil); app.activate(ignoringOtherApps: true)
func espera(_ s: Double) { RunLoop.main.run(until: Date().addingTimeInterval(s)) }
var res: [String: [(Int, Double, Double, Double, Double)]] = [:]; var cpu: [String: Double] = [:], ebs: [String: [String: Int64]] = [:], tot: [String: Double] = [:]
func mede(_ nome: String, _ f: () -> Void) {
  lk.withLock { q.removeAll() }; let to0 = sc("debug.nvaccel_surface_gpu_timeouts"), c0 = wsCPU(), e0 = eb(), t0 = CACurrentMediaTime(); f(); let chamada = CACurrentMediaTime() - t0; espera(max(0.05, 1.3 - chamada))
  let t = CACurrentMediaTime() - t0; let e1 = eb(); cpu[nome, default: 0] += wsCPU() - c0; tot[nome, default: 0] += t
  for (k, v) in e1 { ebs[nome, default: [:]][k, default: 0] += v - (e0[k] ?? 0) }
  let s = lk.withLock { q }; guard s.count > 2 else { return }
  let iv = zip(s.dropFirst(), s).map { ($0.0 - $1.0) * 1000 }
  // quadros da animacao: os de 0 a 0,6 s
  let an = s.filter { $0.0 - t0 < 0.6 }; let ia = zip(an.dropFirst(), an).map { ($0.0 - $1.0) * 1000 }.sorted()
  for (x, y) in zip(an.dropFirst(), an) where x.1 == 1 { let t = (x.0 - y.0) * 1000, v = Double(x.3) / 1000, c = Double(x.2) / 1000; partes[nome, default: []].append((t, v, c)) }
  esp[nome, default: 0] += sc("debug.nvaccel_surface_gpu_timeouts") - to0; _ = iv; res[nome, default: []].append((an.reduce(0) { $0 + Int($1.1) }, ia.isEmpty ? 0 : ia[ia.count / 2], ia.last ?? 0, (s[0].0 - t0) * 1000, chamada * 1000)) }
var partes: [String: [(Double, Double, Double)]] = [:], esp: [String: Int64] = [:]
espera(2)
mede("parado") {}
for _ in 0..<rep { mede("minimizar") { w.miniaturize(nil) }; espera(0.4); mede("restaurar") { w.deminiaturize(nil) }; espera(0.4); mede("maximizar") { w.zoom(nil) }; espera(0.4); mede("reduzir") { w.zoom(nil) }; espera(0.4) }
func p(_ s: String, _ n: Int) -> String { s.padding(toLength: n, withPad: " ", startingAt: 0) }
for n in ["parado", "minimizar", "restaurar", "maximizar", "reduzir"] { guard let r = res[n] else { print(n, "sem quadros"); continue }
  print(p(n, 10) + " | quadros em 0,6 s: " + r.map { "\($0.0)" }.joined(separator: " ") + " | mediana ms: " + r.map { String(format: "%.0f", $0.1) }.joined(separator: " ") + " | maior buraco ms: " + r.map { String(format: "%.0f", $0.2) }.joined(separator: " ") + " | 1o quadro ms: " + r.map { String(format: "%.0f", $0.3) }.joined(separator: " "))
  let e = ebs[n]!, k = Double(r.count); print(String(format: "           WindowServer %.0f%% de um nucleo | por vez: %.0f lotes, %.0f buffers, lookup %.1f ms, reloc %.1f ms, submit %.1f ms, throttle %.1f ms", cpu[n]! / tot[n]! * 100, Double(e["calls"] ?? 0) / k, Double(e["bufs"] ?? 0) / k, Double(e["lookup"] ?? 0) / k / 1000, Double(e["reloc"] ?? 0) / k / 1000, Double(e["submit"] ?? 0) / k / 1000, Double(e["r_throttle"] ?? 0) / k / 1000))
  let q = partes[n] ?? []; let m = { (f: ((Double, Double, Double)) -> Double) in q.isEmpty ? 0 : q.map(f).reduce(0, +) / Double(q.count) }
  print(String(format: "           quadro medio %.1f ms = preparo + GPU %.1f | espera da tela %.1f | copia %.1f ; estouros de 100 ms: %d", m { $0.0 }, m { $0.0 - $0.1 - $0.2 }, m { $0.1 }, m { $0.2 }, esp[n] ?? 0)) }
viva = false
