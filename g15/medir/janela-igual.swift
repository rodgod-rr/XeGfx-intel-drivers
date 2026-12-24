// Uma janela AppKit de verdade (texto, botoes, material translucido, rolagem, camadas com mistura) e redimensionada e mexida em passos, e a
// imagem final de cada etapa e gravada em <pasta>/<n>.png pelo proprio macOS (screencapture). Rode com a chave em 0 e em 1 e compare os pixels.
//   swiftc -O g15/medir/janela-igual.swift -o out/janela-igual
//   DYLD_INSERT_LIBRARIES=out/usa-plugin.dylib PLUGIN=<binario> NVMTL_PROCESS_ENV=1 NVMTL_LIVE_READS=0|1 out/janela-igual <pasta>
import AppKit
let pasta = CommandLine.arguments[1]; let app = NSApplication.shared; app.setActivationPolicy(.accessory)
let w = NSWindow(contentRect: NSRect(x: 80, y: 120, width: 900, height: 600), styleMask: [.titled, .resizable, .closable], backing: .buffered, defer: false)
let v = NSView(frame: w.contentView!.bounds); v.autoresizingMask = [.width, .height]; v.wantsLayer = true; v.layer!.backgroundColor = NSColor(srgbRed: 0.93, green: 0.95, blue: 0.9, alpha: 1).cgColor; w.contentView = v; w.title = "janela-igual"
let sc = NSScrollView(frame: NSRect(x: 20, y: 20, width: 420, height: 560)); sc.autoresizingMask = [.width, .height]; sc.hasVerticalScroller = false; let tv = NSTextView(frame: sc.bounds); tv.autoresizingMask = [.width]; tv.isVerticallyResizable = true
tv.string = (0..<260).map { "Linha \($0): o texto se refaz quando a janela muda de tamanho, com acentos e números \($0 * 37 % 1000)." }.joined(separator: " "); tv.insertionPointColor = .clear; sc.documentView = tv; v.addSubview(sc)
let ef = NSVisualEffectView(frame: NSRect(x: 460, y: 20, width: 200, height: 260)); ef.material = .sheet; ef.blendingMode = .withinWindow; ef.state = .active; ef.autoresizingMask = [.minXMargin]; v.addSubview(ef)
for i in 0..<5 { let b = NSButton(title: "Botão \(i)", target: nil, action: nil); b.frame = NSRect(x: 470, y: 300 + i * 34, width: 120, height: 30); b.autoresizingMask = [.minXMargin]; v.addSubview(b) }
let h = NSView(frame: NSRect(x: 600, y: 240, width: 290, height: 300)); let hl = CALayer(); hl.backgroundColor = NSColor(srgbRed: 0.7, green: 0.8, blue: 0.95, alpha: 1).cgColor; h.layer = hl; h.wantsLayer = true; h.autoresizingMask = [.minXMargin]; v.addSubview(h)   // uma view dona da propria camada
let g = CALayer(); g.frame = CGRect(x: 40, y: 60, width: 220, height: 220); g.backgroundColor = NSColor.systemTeal.cgColor; g.cornerRadius = 24; g.shadowOpacity = 0.5; g.shadowRadius = 9; hl.addSublayer(g)
let m = CALayer(); m.frame = CGRect(x: 10, y: 20, width: 160, height: 160); m.backgroundColor = NSColor(srgbRed: 0.9, green: 0.4, blue: 0.5, alpha: 0.9).cgColor; m.compositingFilter = "multiplyBlendMode"; hl.addSublayer(m)
func roda(_ s: Double) { RunLoop.main.run(until: Date(timeIntervalSinceNow: s)) }
func foto(_ n: Int) { roda(0.45); let p = Process(); p.executableURL = URL(fileURLWithPath: "/usr/sbin/screencapture"); p.arguments = ["-x", "-o", "-l", "\(w.windowNumber)", "\(pasta)/\(n).png"]; try? p.run(); p.waitUntilExit() }
func tam(_ a: CGFloat, _ b: CGFloat, _ passos: Int) { let f = w.frame; for i in 1...passos { let t = CGFloat(i) / CGFloat(passos); w.setFrame(NSRect(x: f.minX, y: f.minY, width: f.width + (a - f.width) * t, height: f.height + (b - f.height) * t), display: true); roda(0.012) } }
w.makeKeyAndOrderFront(nil); foto(0); tam(1240, 720, 14); foto(1); tam(777, 531, 12); foto(2)
for i in 0..<20 { sc.contentView.scroll(to: NSPoint(x: 0, y: CGFloat(i * 23))); sc.reflectScrolledClipView(sc.contentView); roda(0.012) }; foto(3)
CATransaction.begin(); CATransaction.setDisableActions(true); m.position = CGPoint(x: 170, y: 150); g.opacity = 0.6; CATransaction.commit(); foto(4)
tam(1500, 760, 16); m.compositingFilter = "screenBlendMode"; foto(5); tv.string = "Curto."; foto(6); tam(1001, 643, 9); foto(7); exit(0)
