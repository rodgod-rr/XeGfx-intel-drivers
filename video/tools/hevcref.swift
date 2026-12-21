// hevcref: HEVC test streams and reference frames for the XeGfx decoder, with Apple's software codecs only.
//   hevcref gen <out.h265> <out.yuv> <frames> <width> <height> [bframes] [10bit] [mov=<out.mov>]
// writes an Annex B HEVC stream (Main, or Main 10) and, for each frame in display order, its picture as Apple's
// software decoder returns it: NV12, or P010 for 10-bit (16-bit little-endian samples, value in the top 10 bits);
// width x height luma, then interleaved chroma, no padding. mov=: the same samples in a QuickTime movie (hvc1).
import AVFoundation
import Foundation
import VideoToolbox
import CoreMedia

func die(_ s: String) -> Never { FileHandle.standardError.write((s + "\n").data(using: .utf8)!); exit(1) }
let a = CommandLine.arguments
guard a.count >= 7, a[1] == "gen", let n = Int(a[4]), let w = Int(a[5]), let h = Int(a[6]) else {
    die("usage: hevcref gen <out.h265> <out.yuv> <frames> <width> <height> [bframes] [10bit] [mov=<out.mov>]")
}
let bframes = a.contains("bframes"), ten = a.contains("10bit")
let movPath = a.first { $0.hasPrefix("mov=") }.map { String($0.dropFirst(4)) }
let pf = ten ? kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange : kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange
let bps = ten ? 2 : 1

// ---- picture source: moving bars, a moving square and texture; 10-bit uses the two low bits too ----
func makeFrame(_ i: Int) -> CVPixelBuffer {
    var pb: CVPixelBuffer?
    CVPixelBufferCreate(nil, w, h, pf, [kCVPixelBufferIOSurfacePropertiesKey: [:]] as CFDictionary, &pb)
    let p = pb!
    CVPixelBufferLockBaseAddress(p, [])
    let y = CVPixelBufferGetBaseAddressOfPlane(p, 0)!, ys = CVPixelBufferGetBytesPerRowOfPlane(p, 0)
    let c = CVPixelBufferGetBaseAddressOfPlane(p, 1)!, cs = CVPixelBufferGetBytesPerRowOfPlane(p, 1)
    let sx = (i * 7) % w, sy = (i * 3) % h
    func put(_ base: UnsafeMutableRawPointer, _ off: Int, _ v8: Int, _ fine: Int) {
        if ten { base.storeBytes(of: UInt16((v8 * 4 + (fine & 3)) << 6).littleEndian, toByteOffset: off * 2, as: UInt16.self) }
        else { base.storeBytes(of: UInt8(v8), toByteOffset: off, as: UInt8.self) }
    }
    for r in 0..<h { for col in 0..<w {
        var v = 16 + ((col + i * 4) / 8 % 2) * 60 + (r * 100 / h) + ((col * 13 + r * 7) & 15)
        if col >= sx && col < sx + w / 6 && r >= sy && r < sy + h / 6 { v = 220 }
        put(y, r * ys / bps + col, min(235, v), col + r + i)
    } }
    for r in 0..<((h + 1) / 2) { for col in 0..<((w + 1) / 2) {
        put(c, r * cs / bps + col * 2, 128 + ((col + i) % 32) - 16, col)
        put(c, r * cs / bps + col * 2 + 1, 128 + ((r * 2 + i) % 40) - 20, r)
    } }
    CVPixelBufferUnlockBaseAddress(p, [])
    return p
}

// ---- encode with Apple's HEVC encoder ----
var samples: [CMSampleBuffer] = []
var enc: VTCompressionSession?
var st = VTCompressionSessionCreate(allocator: nil, width: Int32(w), height: Int32(h), codecType: kCMVideoCodecType_HEVC,
                                    encoderSpecification: nil, imageBufferAttributes: nil, compressedDataAllocator: nil,
                                    outputCallback: nil, refcon: nil, compressionSessionOut: &enc)
if st != 0 { die("VTCompressionSessionCreate \(st)") }
let e = enc!
VTSessionSetProperty(e, key: kVTCompressionPropertyKey_ProfileLevel, value: ten ? kVTProfileLevel_HEVC_Main10_AutoLevel : kVTProfileLevel_HEVC_Main_AutoLevel)
VTSessionSetProperty(e, key: kVTCompressionPropertyKey_AllowFrameReordering, value: bframes ? kCFBooleanTrue : kCFBooleanFalse)
VTSessionSetProperty(e, key: kVTCompressionPropertyKey_MaxKeyFrameInterval, value: 30 as CFNumber)
VTSessionSetProperty(e, key: kVTCompressionPropertyKey_AverageBitRate, value: (w * h * 4) as CFNumber)
for i in 0..<n {
    let pts = CMTime(value: CMTimeValue(i), timescale: 30)
    st = VTCompressionSessionEncodeFrame(e, imageBuffer: makeFrame(i), presentationTimeStamp: pts, duration: CMTime(value: 1, timescale: 30),
                                         frameProperties: nil, infoFlagsOut: nil) { s, _, sb in
        if s == 0, let sb = sb { samples.append(sb) }
    }
    if st != 0 { die("encode \(st)") }
}
VTCompressionSessionCompleteFrames(e, untilPresentationTimeStamp: .invalid)
if samples.isEmpty { die("no samples") }

// ---- Annex B: parameter sets before each key frame, start codes instead of the 4-byte lengths ----
var out = Data()
let sc: [UInt8] = [0, 0, 0, 1]
for sb in samples {
    let att = CMSampleBufferGetSampleAttachmentsArray(sb, createIfNecessary: false) as? [[CFString: Any]]
    let key = !(att?.first?[kCMSampleAttachmentKey_NotSync] as? Bool ?? false)
    if key, let fd = CMSampleBufferGetFormatDescription(sb) {
        var cnt = 0
        CMVideoFormatDescriptionGetHEVCParameterSetAtIndex(fd, parameterSetIndex: 0, parameterSetPointerOut: nil, parameterSetSizeOut: nil,
                                                           parameterSetCountOut: &cnt, nalUnitHeaderLengthOut: nil)
        for k in 0..<cnt {
            var p: UnsafePointer<UInt8>?; var sz = 0
            CMVideoFormatDescriptionGetHEVCParameterSetAtIndex(fd, parameterSetIndex: k, parameterSetPointerOut: &p,
                                                               parameterSetSizeOut: &sz, parameterSetCountOut: nil, nalUnitHeaderLengthOut: nil)
            out.append(contentsOf: sc); out.append(p!, count: sz)
        }
    }
    let bb = CMSampleBufferGetDataBuffer(sb)!
    var len = 0; var ptr: UnsafeMutablePointer<Int8>?
    CMBlockBufferGetDataPointer(bb, atOffset: 0, lengthAtOffsetOut: nil, totalLengthOut: &len, dataPointerOut: &ptr)
    let b = UnsafeRawPointer(ptr!).assumingMemoryBound(to: UInt8.self)
    var o = 0
    while o + 4 <= len {
        let l = Int(b[o]) << 24 | Int(b[o + 1]) << 16 | Int(b[o + 2]) << 8 | Int(b[o + 3])
        out.append(contentsOf: sc); out.append(b + o + 4, count: l); o += 4 + l
    }
}
try! out.write(to: URL(fileURLWithPath: a[2]))

// ---- reference: Apple's software decoder, frames sorted into display order ----
var dec: VTDecompressionSession?
let dspec = [kVTVideoDecoderSpecification_EnableHardwareAcceleratedVideoDecoder: kCFBooleanFalse] as CFDictionary
let oattr = [kCVPixelBufferPixelFormatTypeKey: pf] as CFDictionary
st = VTDecompressionSessionCreate(allocator: nil, formatDescription: CMSampleBufferGetFormatDescription(samples[0])!,
                                  decoderSpecification: dspec, imageBufferAttributes: oattr, outputCallback: nil,
                                  decompressionSessionOut: &dec)
if st != 0 { die("VTDecompressionSessionCreate \(st)") }
var frames: [(Double, Data)] = []
for sb in samples {
    VTDecompressionSessionDecodeFrame(dec!, sampleBuffer: sb, flags: [], infoFlagsOut: nil) { s, _, img, pts, _ in
        guard s == 0, let p = img else { return }
        CVPixelBufferLockBaseAddress(p, .readOnly)
        var d = Data()
        for pl in 0..<2 {
            let base = CVPixelBufferGetBaseAddressOfPlane(p, pl)!.assumingMemoryBound(to: UInt8.self)
            let stride = CVPixelBufferGetBytesPerRowOfPlane(p, pl)
            let rows = pl == 0 ? h : (h + 1) / 2, bytes = (pl == 0 ? w : (w + 1) / 2 * 2) * bps
            for r in 0..<rows { d.append(base + r * stride, count: bytes) }
        }
        CVPixelBufferUnlockBaseAddress(p, .readOnly)
        frames.append((pts.seconds, d))
    }
}
VTDecompressionSessionWaitForAsynchronousFrames(dec!)
frames.sort { $0.0 < $1.0 }
var ref = Data(); for f in frames { ref.append(f.1) }
try! ref.write(to: URL(fileURLWithPath: a[3]))

// ---- a movie of the same samples ----
if let mp = movPath {
    let url = URL(fileURLWithPath: mp)
    try? FileManager.default.removeItem(at: url)
    let wr = try! AVAssetWriter(outputURL: url, fileType: .mov)
    let inp = AVAssetWriterInput(mediaType: .video, outputSettings: nil, sourceFormatHint: CMSampleBufferGetFormatDescription(samples[0]))
    inp.expectsMediaDataInRealTime = false
    wr.add(inp); wr.startWriting(); wr.startSession(atSourceTime: .zero)
    for sb in samples { while !inp.isReadyForMoreMediaData { usleep(1000) }; inp.append(sb) }
    inp.markAsFinished()
    let sem = DispatchSemaphore(value: 0)
    wr.finishWriting { sem.signal() }
    sem.wait()
    if wr.status != .completed { die("movie: \(String(describing: wr.error))") }
}
print("\(samples.count) samples, \(out.count) bytes of HEVC, \(frames.count) reference frames \(w)x\(h)\(bframes ? " with B-frames" : "")\(ten ? ", 10-bit" : "")")
