// Entrar e sair da tela cheia (botao verde): quadros que o XeGfx pos na tela em cada transicao, sem sudo.
//   tela-cheia nativa [voltas=4] [vazia] [sozinha]   janela propria com barra lateral translucida (ou vazia e opaca), entra e sai sozinha;
//                                              sozinha = com os outros apps escondidos durante a medida
//   entrega->tela: do WindowServer entregar o quadro ate ele estar no painel (GPU + vblank)
//   tela-cheia vigia [segundos=40]   so observa: entre e saia da tela cheia em qualquer app; mede em volta de cada troca de espaco
// Compilar: swiftc -O g15/medir/tela-cheia.swift -o tela-cheia
import AppKit
func sc(_ n: String) -> Int64 { var v: Int64 = 0; var s = 8; return sysctlbyname(n, &v, &s, nil, 0) == 0 ? (s == 4 ? v & 0xffffffff : v) : 0 }
func txt(_ n: String) -> String { var s = 0; sysctlbyname(n, nil, &s, nil, 0); var b = [CChar](repeating: 0, count: s + 1); sysctlbyname(n, &b, &s, nil, 0); return String(cString: b) }
func eb() -> [Double] { // envios, objetos, ms de lookup + reloc + submit (todos os processos)
  let p = txt("debug.xegfx_eb").replacingOccurrences(of: "|", with: " ").split(separator: " ").map(String.init)
  func depois(_ k: String, _ salto: Int) -> Double { guard let i = p.firstIndex(of: k), i + salto < p.count else { return 0 }; return Double(p[i + salto]) ?? 0 }
  return [depois("calls", 1), depois("bufs", 1), (depois("lookup", 2) + depois("reloc", 2) + depois("submit", 2)) / 1000] }
func gpu() -> Double { let p = txt("debug.xegfx_busy").split(separator: " "); guard let i = p.firstIndex(of: "render"), i + 1 < p.count else { return 0 }; return (Double(p[i + 1]) ?? 0) / 1e6 } // ms do motor de desenho
func cpu(_ pid: Int32) -> Double { // segundos de CPU, pelo ps (o WindowServer nao deixa ler por proc_pid_rusage)
  let p = Process(); p.executableURL = URL(fileURLWithPath: "/bin/ps"); p.arguments = ["-o", "time=", "-p", "\(pid)"]; let o = Pipe(); p.standardOutput = o; try! p.run()
  return String(decoding: o.fileHandleForReading.readDataToEndOfFile(), as: UTF8.self).trimmingCharacters(in: .whitespacesAndNewlines).split(separator: ":").reduce(0) { $0 * 60 + (Double($1) ?? 0) } }
func wsPid() -> Int32 { let p = Process(); p.executableURL = URL(fileURLWithPath: "/usr/bin/pgrep"); p.arguments = ["-x", "WindowServer"]; let o = Pipe(); p.standardOutput = o; try! p.run()
  return Int32(String(decoding: o.fileHandleForReading.readDataToEndOfFile(), as: UTF8.self).split(separator: "\n").first ?? "0") ?? 0 }
struct Q { let t: Double, n: Int64, espera: Double, mhz: Double, troca: Double }
nonisolated(unsafe) var q: [Q] = []; let lk = NSLock()
let th = Thread { var u = sc("debug.xeaccel_iop_ok")
  while true { let v = sc("debug.xeaccel_iop_ok")
    if v != u { let f = txt("debug.xegfx_freq").split(separator: " "); let a = Q(t: CACurrentMediaTime(), n: v - u, espera: Double(sc("debug.xeaccel_iop_vbl_wait_us")) / 1000, mhz: f.count > 1 ? Double(f[1]) ?? 0 : 0, troca: Double(sc("debug.xeaccel_iop_xe_async_us")) / 1000); lk.withLock { q.append(a) }; u = v }
    usleep(400) } }
th.qualityOfService = .userInteractive; th.start()
func espera(_ s: Double, ate: () -> Bool = { false }) { // processa os eventos do AppKit: sem isso a transicao nao termina e a proxima e ignorada
  let fim = Date().addingTimeInterval(s)
  while Date() < fim, !ate() { autoreleasepool { if let e = NSApp.nextEvent(matching: .any, until: min(fim, Date().addingTimeInterval(0.02)), inMode: .default, dequeue: true) { NSApp.sendEvent(e) } } } }
func linha(_ nome: String, _ a: Double, _ b: Double, _ extra: String = "") {
  let s = lk.withLock { q.filter { $0.t >= a && $0.t <= b } }; guard s.count > 2 else { print(nome, "sem quadros"); return }
  let iv = zip(s.dropFirst(), s).map { ($0.t - $1.t) * 1000 }, o = iv.sorted(), tr = s.map(\.troca).sorted(), k = Double(s.count)
  print(String(format: "%@ | %3.0f q/s | intervalo mediana %.0f, p90 %.0f, maior %.0f ms | buracos > 25 ms: %d, > 50 ms: %d | espera da tela %.1f ms | entrega->tela mediana %.0f, p90 %.0f ms | GPU %.0f MHz%@", nome.padding(toLength: 8, withPad: " ", startingAt: 0),
    Double(s.reduce(0) { $0 + $1.n }) / (b - a), o[o.count / 2], o[Int(Double(o.count) * 0.9)], o.last!, iv.filter { $0 > 25 }.count, iv.filter { $0 > 50 }.count, s.map(\.espera).reduce(0, +) / k, tr[tr.count / 2], tr[Int(Double(tr.count) * 0.9)], s.map(\.mhz).reduce(0, +) / k, extra)) }
func fase(_ n: String) { if let f = ProcessInfo.processInfo.environment["FASE"] { try? n.write(toFile: f, atomically: true, encoding: .utf8) } } // para o tela-cheia-gpu.sh
let app = NSApplication.shared; let arg = CommandLine.arguments, modo = arg.count > 1 ? arg[1] : "nativa", num = arg.count > 2 ? Int(arg[2])! : 0
let ws = wsPid(), lost0 = sc("debug.xeaccel_iop_xe_async_lost"), to0 = sc("debug.xeaccel_surface_gpu_timeouts")
setvbuf(stdout, nil, _IONBF, 0)
var trocas: [(Double, String)] = []
var feitas: [Double] = []
for n in [NSWindow.didEnterFullScreenNotification, NSWindow.didExitFullScreenNotification] { NotificationCenter.default.addObserver(forName: n, object: nil, queue: .main) { _ in feitas.append(CACurrentMediaTime()) } }
app.finishLaunching()
NSWorkspace.shared.notificationCenter.addObserver(forName: NSWorkspace.activeSpaceDidChangeNotification, object: nil, queue: .main) { _ in
  trocas.append((CACurrentMediaTime(), NSWorkspace.shared.frontmostApplication?.localizedName ?? "?")) }
if modo == "vigia" {
  app.setActivationPolicy(.prohibited); let N = Double(num == 0 ? 40 : num); print("observando por \(Int(N)) s: entre e saia da tela cheia, esperando ~3 s entre uma e outra")
  let c0 = cpu(ws), t0 = CACurrentMediaTime(); espera(N); let c1 = cpu(ws), t1 = CACurrentMediaTime()
  print(String(format: "WindowServer %.0f%% de um nucleo no periodo; %d trocas de espaco", (c1 - c0) / (t1 - t0) * 100, trocas.count))
  for (i, (t, nome)) in trocas.enumerated() { linha("troca \(i + 1)", t - 1.0, t + 0.7, " | " + nome) }
} else {
  app.setActivationPolicy(.regular)
  let w = NSWindow(contentRect: NSRect(x: 350, y: 250, width: 900, height: 600), styleMask: [.titled, .closable, .miniaturizable, .resizable], backing: .buffered, defer: false)
  w.title = "Teste de tela cheia (fecha sozinho)"; w.collectionBehavior = .fullScreenPrimary
  let r = w.contentLayoutRect, raiz = NSView(frame: r), lado = NSVisualEffectView(frame: NSRect(x: 0, y: 0, width: 220, height: r.height)); lado.blendingMode = .behindWindow; lado.material = .sidebar; lado.autoresizingMask = [.height]
  let tv = NSTextView(frame: NSRect(x: 220, y: 0, width: r.width - 220, height: r.height)); tv.string = String(repeating: "Texto de teste para a janela do G15. ", count: 250); tv.autoresizingMask = [.width, .height]
  if arg.contains("vazia") { raiz.wantsLayer = true; raiz.layer!.backgroundColor = NSColor.white.cgColor } else { raiz.addSubview(lado); raiz.addSubview(tv) }
  w.contentView = raiz; w.makeKeyAndOrderFront(nil); app.activate(ignoringOtherApps: true); espera(1)
  // "sozinha": esconde os outros apps durante a medida e no fim mostra de volta so os que escondeu
  let outros = arg.contains("sozinha") ? NSWorkspace.shared.runningApplications.filter { $0.activationPolicy == .regular && !$0.isHidden && $0 != NSRunningApplication.current } : []
  outros.forEach { $0.hide() }; defer { outros.forEach { $0.unhide() }; espera(1) }; espera(1.5)
  for i in 0..<(2 * (num == 0 ? 4 : num)) { let c0 = cpu(ws), e0 = eb(), g0 = gpu(), k = trocas.count, f = feitas.count, a = CACurrentMediaTime(); fase(i % 2 == 0 ? "entrar" : "sair"); w.toggleFullScreen(nil); espera(4) { feitas.count > f }; fase("parado")
    let g1 = gpu(), c1 = cpu(ws), e1 = eb(), t1 = CACurrentMediaTime(), n = max(1, e1[0] - e0[0])
    linha(i % 2 == 0 ? "entrar" : "sair", a, t1, String(format: " | desenho %.0f ms | durou %.2f s | WS %.0f%% | %.0f envios, %.0f objetos e %.2f ms de kernel por envio | espaco mudou em %@", g1 - g0, feitas.count > f ? t1 - a : -1, (c1 - c0) / (t1 - a) * 100, n, (e1[1] - e0[1]) / n, (e1[2] - e0[2]) / n,
      trocas.count > k ? String(format: "%.2f s", trocas[k].0 - a) : "-")); espera(0.8) }
}
print("quadros perdidos: \(sc("debug.xeaccel_iop_xe_async_lost") - lost0); composicoes atrasadas (100 ms/1 s): \(sc("debug.xeaccel_surface_gpu_timeouts") - to0)")
