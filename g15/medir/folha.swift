// Junta fotos numa folha so: folha <saida.png> <colunas> <foto.png>...
import AppKit
let a = CommandLine.arguments, col = Int(a[2])!, f = a.dropFirst(3).map { NSImage(contentsOfFile: $0) }, t = f.compactMap { $0?.size }.first!
let lin = (f.count + col - 1) / col, w = Int(t.width), h = Int(t.height)
let r = NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: w * col, pixelsHigh: h * lin, bitsPerSample: 8, samplesPerPixel: 4, hasAlpha: true, isPlanar: false, colorSpaceName: .deviceRGB, bytesPerRow: 0, bitsPerPixel: 0)!
NSGraphicsContext.current = NSGraphicsContext(bitmapImageRep: r); NSColor.gray.setFill(); NSRect(x: 0, y: 0, width: w * col, height: h * lin).fill()
for (i, m) in f.enumerated() { m?.draw(in: NSRect(x: i % col * w, y: (lin - 1 - i / col) * h, width: w, height: h)) }
NSGraphicsContext.current?.flushGraphics(); try! r.representation(using: .png, properties: [:])!.write(to: URL(fileURLWithPath: a[1]))
