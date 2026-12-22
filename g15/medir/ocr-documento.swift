// xe-visiondoc: reprodutor do hang de computacao do Vision (#239 do WhateverXe, gupaixao 08/12).
// N pedidos RecognizeDocumentsRequest em paralelo sobre imagens sinteticas de texto (ate 3000x4000),
// com a computacao presa na GPU escolhida (padrao: a Intel). Para no primeiro .gpuRestart novo
// em /Library/Logs/DiagnosticReports ou ao fim do tempo.
//   swiftc -O -o xe-visiondoc xe-visiondoc.swift
//   ./xe-visiondoc [paralelo=8] [minutos=20] [gpu=intel|nvidia|auto]
import Foundation
import Vision
import CoreML
import CoreGraphics
import CoreText
import Metal

let args = CommandLine.arguments
let par = args.count > 1 ? Int(args[1]) ?? 8 : 8
let minutes = args.count > 2 ? Double(args[2]) ?? 20 : 20
let want = args.count > 3 ? args[3].lowercased() : "intel"

func log(_ s: String) {
  let f = DateFormatter(); f.dateFormat = "HH:mm:ss"
  print("\(f.string(from: Date())) \(s)"); fflush(stdout)
}

let words = ["GPU", "walker", "semaphore", "context", "Vision", "document", "recognition", "Tahoe",
             "UHD", "Raptor", "Lake", "macOS", "kernel", "submission", "firmware", "doorbell", "queue",
             "pipeline", "texture", "compute", "render", "stamp", "engine", "reset", "OpenCore"]

nonisolated(unsafe) var verdade: [Int: String] = [:]
func makeImage(w: Int, h: Int, seed: Int) -> CGImage {
  let cs = CGColorSpaceCreateDeviceRGB()
  let ctx = CGContext(data: nil, width: w, height: h, bitsPerComponent: 8, bytesPerRow: 0, space: cs,
                      bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
  ctx.setFillColor(CGColor(red: 1, green: 1, blue: 1, alpha: 1)); ctx.fill(CGRect(x: 0, y: 0, width: w, height: h))
  var rng = UInt64(seed &* 2654435761 &+ 12345)
  func rnd(_ n: Int) -> Int { rng = rng &* 6364136223846793005 &+ 1442695040888963407; return Int((rng >> 33) % UInt64(n)) }
  let fontSize = CGFloat(max(14, h / 90))
  let font = CTFontCreateWithName("Helvetica" as CFString, fontSize, nil)
  var y = CGFloat(h) - fontSize * 2
  var nl = 0
  while y > fontSize && nl < 8 { nl += 1
    var line = ""
    for _ in 0..<(6 + rnd(8)) { line += words[rnd(words.count)] + (rnd(5) == 0 ? ", " : " ") }
    if rnd(6) == 0 { line = "\(rnd(999)). " + line }
    verdade[seed, default: ""] += line + " "
    let attr = NSAttributedString(string: line, attributes: [
      NSAttributedString.Key(kCTFontAttributeName as String): font,
      NSAttributedString.Key(kCTForegroundColorAttributeName as String): CGColor(red: 0, green: 0, blue: 0, alpha: 1)])
    let ctl = CTLineCreateWithAttributedString(attr)
    ctx.textPosition = CGPoint(x: fontSize * 2, y: y); CTLineDraw(ctl, ctx)
    y -= fontSize * (rnd(4) == 0 ? 2.6 : 1.5)
  }
  return ctx.makeImage()!
}

func gpuRestarts() -> Set<String> {
  let d = "/Library/Logs/DiagnosticReports"
  let all = (try? FileManager.default.contentsOfDirectory(atPath: d)) ?? []
  return Set(all.filter { $0.contains("gpuRestart") })
}

// GPU escolhida
var chosen: MTLDevice? = nil
if want != "auto" && want != "cpu" {
  for d in MTLCopyAllDevices() {
    let n = d.name.lowercased()
    if (want == "intel" && (n.contains("intel") || n.contains("uhd"))) || (want == "nvidia" && (n.contains("nvidia") || n.contains("rtx") || n.contains("geforce"))) { chosen = d }
  }
  guard chosen != nil else { log("GPU '\(want)' nao encontrada: \(MTLCopyAllDevices().map { $0.name })"); exit(2) }
}

func request() -> RecognizeDocumentsRequest {
  var r = RecognizeDocumentsRequest()
  if want == "cpu" { for (stage, devs) in r.supportedComputeStageDevices {
    if let c = devs.first(where: { if case .cpu = $0 { return true }; return false }) { r.setComputeDevice(c, for: stage) } }; return r }
  if let dev = chosen {
    for (stage, devs) in r.supportedComputeStageDevices {
      if let g = devs.first(where: { if case .gpu(let m) = $0 { return m.metalDevice.registryID == dev.registryID }; return false }) {
        r.setComputeDevice(g, for: stage)
      }
    }
  }
  return r
}

let probe = request()
log("GPU: \(chosen?.name ?? "auto") | paralelo \(par) | \(Int(minutes)) min")
for (stage, devs) in probe.supportedComputeStageDevices {
  log("  estagio \(stage): \(devs.map { "\($0)" }.joined(separator: ", "))")
}

let sizes = [(3000, 4000), (2480, 3508), (1700, 2200), (1240, 1754)]
log("gerando imagens...")
var images: [CGImage] = []
for i in 0..<8 { let s = sizes[i % sizes.count]; images.append(makeImage(w: s.0, h: s.1, seed: i)) }


func pal(_ t: String) -> [String: Int] { var d: [String: Int] = [:]
  for w in t.lowercased().split(whereSeparator: { !$0.isLetter && !$0.isNumber }) { d[String(w), default: 0] += 1 }; return d }
let quais = args.count > 4 ? args[4].split(separator: ",").map { Int($0)! } : [0, 1, 2, 3]
for i in quais {
  let t0 = Date()
  do { let r = try await request().perform(on: images[i])
    let txt = r.map { $0.document.text.transcript }.joined(separator: "\n")
    let o = pal(txt), v = pal(verdade[i] ?? "")
    let tot = v.values.reduce(0, +), ok = v.reduce(0) { $0 + min($1.value, o[$1.key] ?? 0) }
    print("IMG \(i) \(ok)/\(tot) \(String(format: "%.2f", Date().timeIntervalSince(t0)))s"); if args.count > 5 { print("VERDADE \(verdade[i]!)\nLIDO\n\(txt)") }; fflush(stdout)
  } catch { print("IMG \(i) erro \(error)") }
}
