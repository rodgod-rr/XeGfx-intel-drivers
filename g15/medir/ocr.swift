// OCR do Vision contra o texto certo (gerado aqui, sempre igual). O dispositivo pedido NAO vale para os modelos: a MPS escolhe
// a GPU por conta propria. Para prender na UHD: finge-gpu.m com FINGE=i.lowPower=0. Em paginas de documento: ocr-documento.swift.
//   ocr [auto|uhd|rtx|cpu] [paginas=6]      swiftc -O g15/medir/ocr.swift -o out/ocr
import Vision
import AppKit
import CoreML
let a = CommandLine.arguments, modo = a.count > 1 ? a[1] : "auto", N = a.count > 2 ? Int(a[2])! : 6
func nome(_ d: MLComputeDevice) -> String { switch d { case .cpu: return "CPU"; case .gpu(let g): return "GPU " + g.metalDevice.name; case .neuralEngine: return "ANE"; @unknown default: return "?" } }
var semente: UInt64 = 42; func r(_ n: Int) -> Int { semente = semente &* 6364136223846793005 &+ 1442695040888963407; return Int((semente >> 33) % UInt64(n)) }
let pal = "casa livro mesa janela carro verde azul ponte cidade tempo escola papel musica campo noite chuva praia fogo vento pedra porta sapato relogio caneta".split(separator: " ").map(String.init)
func pagina() -> (CGImage, [String]) {
  let linhas = (0..<24).map { _ in (0..<6).map { _ in r(4) == 0 ? String(1000 + r(9000)) : pal[r(pal.count)] }.joined(separator: " ") }
  let c = CGContext(data: nil, width: 1400, height: 1000, bitsPerComponent: 8, bytesPerRow: 0, space: CGColorSpace(name: CGColorSpace.sRGB)!, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
  c.setFillColor(.white); c.fill(CGRect(x: 0, y: 0, width: 1400, height: 1000)); NSGraphicsContext.current = NSGraphicsContext(cgContext: c, flipped: false)
  for (i, l) in linhas.enumerated() { (l as NSString).draw(at: NSPoint(x: 40, y: 950 - i * 40), withAttributes: [.font: NSFont.systemFont(ofSize: 24), .foregroundColor: NSColor.black]) }
  return (c.makeImage()!, linhas) }
var ms: [Double] = [], certas = 0, total = 0, erradas: [String] = []
for p in 0..<N { let (img, quer) = pagina(), q = VNRecognizeTextRequest(); q.recognitionLevel = .accurate; q.usesLanguageCorrection = false; q.recognitionLanguages = ["pt-BR"]
  let disp = (try? q.supportedComputeStageDevices) ?? [:]
  if p == 0 { for (k, v) in disp { print("etapa \(k.rawValue): \(v.map(nome).joined(separator: ", ")) | escolhido: \(q.computeDevice(for: k).map(nome) ?? "automatico")") } }
  if modo != "auto" { for (k, v) in disp { let alvo = modo == "cpu" ? "CPU" : modo == "uhd" ? "Intel" : "NVIDIA"
    if let d = v.first(where: { nome($0).contains(alvo) }) { q.setComputeDevice(d, for: k) } else if p == 0 { print("sem \(alvo) na etapa \(k.rawValue)") } } }
  let t = CACurrentMediaTime()
  do { try VNImageRequestHandler(cgImage: img).perform([q]) } catch { print("erro: \(error.localizedDescription)"); continue }
  ms.append((CACurrentMediaTime() - t) * 1000)
  let leu = Set((q.results ?? []).compactMap { $0.topCandidates(1).first?.string }); total += quer.count
  for l in quer { if leu.contains(l) { certas += 1 } else if erradas.count < 3 { erradas.append(l) } } }
let o = ms.dropFirst().sorted()
print(String(format: "%@: %d de %d linhas certas | 1a pagina %.0f ms, mediana das outras %.0f ms", modo, certas, total, ms.first ?? 0, o.isEmpty ? 0 : o[o.count / 2])); if !erradas.isEmpty { print("  faltou:", erradas) }
