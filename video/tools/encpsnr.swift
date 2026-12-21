// encpsnr: decodes an Annex B H.264 or HEVC file with Apple's software decoder and compares it with the raw source.
//   encpsnr <h264|hevc> <in> <source.yuv> <width> <height> [10bit]     exit 0: every picture decoded, none below 30 dB
import Foundation
import VideoToolbox
import CoreMedia
func die(_ s: String) -> Never { FileHandle.standardError.write((s + "\n").data(using: .utf8)!); exit(1) }
let a = CommandLine.arguments
guard a.count >= 6, let w = Int(a[4]), let h = Int(a[5]) else { die("usage: encpsnr <h264|hevc> <in> <source.yuv> <w> <h> [10bit]") }
let hevc = a[1] == "hevc", ten = a.count > 6 && a[6] == "10bit", bps = ten ? 2 : 1
let bs = [UInt8](try! Data(contentsOf: URL(fileURLWithPath: a[2]))), src = try! Data(contentsOf: URL(fileURLWithPath: a[3]), options: .alwaysMapped)
var nals: [ArraySlice<UInt8>] = []; var i = 0, st = -1
while i + 2 < bs.count {
    if bs[i] == 0 && bs[i+1] == 0 && bs[i+2] == 1 { if st >= 0 { var e = i; while e > st && bs[e-1] == 0 { e -= 1 }; nals.append(bs[st..<e]) }; st = i + 3; i += 3 } else { i += 1 }
}
if st >= 0 { nals.append(bs[st...]) }
var sets: [Int: [UInt8]] = [:]; var fmt: CMVideoFormatDescription?; var ses: VTDecompressionSession?
var n = 0, bad = 0, sum = 0.0, worst = 99.0, wi = -1
func check(_ pb: CVPixelBuffer) {
    CVPixelBufferLockBaseAddress(pb, .readOnly); defer { CVPixelBufferUnlockBaseAddress(pb, .readOnly) }
    if CVPixelBufferGetWidth(pb) != w || CVPixelBufferGetHeight(pb) != h { die("decoded size \(CVPixelBufferGetWidth(pb))x\(CVPixelBufferGetHeight(pb))") }
    let fsz = w * h * 3 / 2 * bps; if (n + 1) * fsz > src.count { die("more pictures than the source") }
    var se = 0.0
    src.withUnsafeBytes { (s: UnsafeRawBufferPointer) in
        var o = n * fsz
        for p in 0..<2 { let b = CVPixelBufferGetBaseAddressOfPlane(pb, p)!, sb = CVPixelBufferGetBytesPerRowOfPlane(pb, p)
            for y in 0..<(p == 0 ? h : h / 2) { let r = b + y * sb; var e: Int = 0
                if ten { let q = r.assumingMemoryBound(to: UInt16.self), t = (s.baseAddress! + o).assumingMemoryBound(to: UInt16.self); for x in 0..<w { let d = Int(q[x] >> 6) - Int(t[x] >> 6); e += d * d } }
                else { let q = r.assumingMemoryBound(to: UInt8.self), t = (s.baseAddress! + o).assumingMemoryBound(to: UInt8.self); for x in 0..<w { let d = Int(q[x]) - Int(t[x]); e += d * d } }
                se += Double(e); o += w * bps } } }
    let pk = ten ? 1023.0 : 255.0, p = se == 0 ? 99 : 10 * log10(pk * pk * Double(w * h * 3 / 2) / se)
    sum += p; if p < worst { worst = p; wi = n }; if p < 30 { bad += 1 }; n += 1
}
func open() {
    let order = hevc ? [32, 33, 34] : [7, 8]; let ps = order.compactMap { sets[$0] }; if ps.count != order.count { die("parameter sets missing") }
    let ptr = ps.map { p -> UnsafePointer<UInt8> in let m = UnsafeMutablePointer<UInt8>.allocate(capacity: p.count); m.initialize(from: p, count: p.count); return UnsafePointer(m) }
    let r = hevc ? CMVideoFormatDescriptionCreateFromHEVCParameterSets(allocator: nil, parameterSetCount: 3, parameterSetPointers: ptr, parameterSetSizes: ps.map { $0.count }, nalUnitHeaderLength: 4, extensions: nil, formatDescriptionOut: &fmt)
                 : CMVideoFormatDescriptionCreateFromH264ParameterSets(allocator: nil, parameterSetCount: 2, parameterSetPointers: ptr, parameterSetSizes: ps.map { $0.count }, nalUnitHeaderLength: 4, formatDescriptionOut: &fmt)
    if r != 0 { die("format description \(r)") }
    let spec = [kVTVideoDecoderSpecification_EnableHardwareAcceleratedVideoDecoder: false] as CFDictionary
    let at = [kCVPixelBufferPixelFormatTypeKey: ten ? kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange : kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange] as CFDictionary
    let r2 = VTDecompressionSessionCreate(allocator: nil, formatDescription: fmt!, decoderSpecification: spec, imageBufferAttributes: at, outputCallback: nil, decompressionSessionOut: &ses)
    if r2 != 0 { die("decoder \(r2)") }
}
for nal in nals {
    let t = hevc ? Int(nal.first! >> 1) & 63 : Int(nal.first!) & 31
    if (hevc && (32...34).contains(t)) || (!hevc && (t == 7 || t == 8)) { sets[t] = [UInt8](nal); continue }
    guard hevc ? t < 32 : (t == 1 || t == 5) else { continue }
    if ses == nil { open() }
    var d = [UInt8](); let l = UInt32(nal.count); d += [UInt8(l >> 24), UInt8(l >> 16 & 255), UInt8(l >> 8 & 255), UInt8(l & 255)]; d += nal
    var bb: CMBlockBuffer?; CMBlockBufferCreateWithMemoryBlock(allocator: nil, memoryBlock: nil, blockLength: d.count, blockAllocator: nil, customBlockSource: nil, offsetToData: 0, dataLength: d.count, flags: 0, blockBufferOut: &bb)
    CMBlockBufferReplaceDataBytes(with: d, blockBuffer: bb!, offsetIntoDestination: 0, dataLength: d.count)
    var sb: CMSampleBuffer?; var sz = d.count
    CMSampleBufferCreateReady(allocator: nil, dataBuffer: bb, formatDescription: fmt, sampleCount: 1, sampleTimingEntryCount: 0, sampleTimingArray: nil, sampleSizeEntryCount: 1, sampleSizeArray: &sz, sampleBufferOut: &sb)
    let r = VTDecompressionSessionDecodeFrame(ses!, sampleBuffer: sb!, flags: [], infoFlagsOut: nil) { s, _, img, _, _ in if let img = img, s == 0 { check(img) } else { bad += 1; print("picture \(n): decode error \(s)") } }
    if r != 0 { print("picture \(n): decode call \(r)"); bad += 1 }
}
if let s = ses { VTDecompressionSessionWaitForAsynchronousFrames(s) }
print(String(format: "%d pictures decoded, mean PSNR %.2f dB, worst %.2f dB (picture %d), %d bad", n, n > 0 ? sum / Double(n) : 0, worst, wi, bad))
exit(n > 0 && bad == 0 ? 0 : 1)
