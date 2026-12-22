// Conta os cartoes de desenhos.html que sumiram: desenhos-confere <referencia.png> <foto.png>...
import AppKit
func ler(_ p: String) -> NSBitmapImageRep? { (try? Data(contentsOf: URL(fileURLWithPath: p))).flatMap { NSBitmapImageRep(data: $0) } }
let a = CommandLine.arguments, nomes = "solido raio2 raio20 grad gradraio borda bordaraio sombra transp opac filtro girado clip radial mistura mascara".split(separator: " ").map(String.init)
// a barra de aviso do Chrome ocupa ate y=139; cartao = 150x60 a partir de (20,20) da pagina
func dif(_ r: NSBitmapImageRep, _ f: NSBitmapImageRep, _ x0: Int, _ y0: Int) -> Double { var s = 0.0, n = 0.0
  for y in stride(from: y0, to: y0 + 60, by: 1) { for x in stride(from: x0, to: x0 + 150, by: 3) { guard let p = r.colorAt(x: x, y: y), let q = f.colorAt(x: x, y: y) else { continue }
    s += abs(Double(p.redComponent - q.redComponent)) + abs(Double(p.greenComponent - q.greenComponent)) + abs(Double(p.blueComponent - q.blueComponent)); n += 1 } }; return s / max(n, 1) }
guard let ref = ler(a[1]) else { print("sem referencia"); exit(1) }
for p in a.dropFirst(2) { guard let f = ler(p) else { print(p, "sem foto"); continue }; var faltam: [String] = []
  for (i, n) in nomes.enumerated() { for m in 0..<2 { if m == 0 && (i == 5 || i == 6) { continue }   // cobertos pelo balao do Chrome na referencia
    if dif(ref, f, 20 + (i % 7) * 175, 139 + 20 + (i / 7) * 90 + m * 290) > 0.02 { faltam.append(n + (m == 1 ? "-c" : "")) } } }
  print("\(URL(fileURLWithPath: p).deletingLastPathComponent().lastPathComponent): \(faltam.count) errados: \(faltam.joined(separator: " "))") }
