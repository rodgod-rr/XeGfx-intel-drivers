// h264ref: test streams and reference frames for the XeGfx video decoder, with Apple's software codecs only
// (the hardware ones may be another GPU's, which would wake it).
//   h264ref gen <out.h264> <out.nv12> <frames> <width> <height> [bframes]
// writes an Annex B H.264 stream and, for each frame in display order, its NV12 picture as Apple's software decoder
// returns it (width x height luma, then interleaved chroma, no padding).
import Foundation
import VideoToolbox
import CoreMedia

func die(_ s: String) -> Never { FileHandle.standardError.write((s + "\n").data(using: .utf8)!); exit(1) }
let a = CommandLine.arguments
guard a.count >= 7, a[1] == "gen", let n = Int(a[4]), let w = Int(a[5]), let h = Int(a[6]) else {
    die("usage: h264ref gen <out.h264> <out.nv12> <frames> <width> <height> [bframes]")
}
let bframes = a.count > 7 && a[7] == "bframes"

// ---- picture source: moving bars, a moving square and some texture, so motion search and references matter ----
func makeFrame(_ i: Int) -> CVPixelBuffer {
    var pb: CVPixelBuffer?
    let attrs = [kCVPixelBufferIOSurfacePropertiesKey: [:]] as CFDictionary
    CVPixelBufferCreate(nil, w, h, kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange, attrs, &pb)
    let p = pb!
    CVPixelBufferLockBaseAddress(p, [])
    let y = CVPixelBufferGetBaseAddressOfPlane(p, 0)!.assumingMemoryBound(to: UInt8.self)
    let ys = CVPixelBufferGetBytesPerRowOfPlane(p, 0)
    let c = CVPixelBufferGetBaseAddressOfPlane(p, 1)!.assumingMemoryBound(to: UInt8.self)
    let cs = CVPixelBufferGetBytesPerRowOfPlane(p, 1)
    let sx = (i * 7) % w, sy = (i * 3) % h
    for r in 0..<h { for col in 0..<w {
        var v = 16 + ((col + i * 4) / 8 % 2) * 60 + (r * 100 / h) + ((col * 13 + r * 7) & 15)
        if col >= sx && col < sx + w / 6 && r >= sy && r < sy + h / 6 { v = 220 }
        y[r * ys + col] = UInt8(min(235, v))
    } }
    for r in 0..<(h / 2) { for col in 0..<(w / 2) {
        c[r * cs + col * 2] = UInt8(128 + ((col + i) % 32) - 16)
        c[r * cs + col * 2 + 1] = UInt8(128 + ((r * 2 + i) % 40) - 20)
    } }
    CVPixelBufferUnlockBaseAddress(p, [])
    return p
}

// ---- encode with Apple's software H.264 encoder ----
var samples: [CMSampleBuffer] = []
let spec = [kVTVideoEncoderSpecification_EncoderID: "com.apple.videotoolbox.videoencoder.h264"] as CFDictionary
var enc: VTCompressionSession?
var st = VTCompressionSessionCreate(allocator: nil, width: Int32(w), height: Int32(h), codecType: kCMVideoCodecType_H264,
                                    encoderSpecification: spec, imageBufferAttributes: nil, compressedDataAllocator: nil,
                                    outputCallback: nil, refcon: nil, compressionSessionOut: &enc)
if st != 0 { die("VTCompressionSessionCreate \(st)") }
let e = enc!
VTSessionSetProperty(e, key: kVTCompressionPropertyKey_ProfileLevel, value: kVTProfileLevel_H264_High_AutoLevel)
VTSessionSetProperty(e, key: kVTCompressionPropertyKey_AllowFrameReordering, value: bframes ? kCFBooleanTrue : kCFBooleanFalse)
VTSessionSetProperty(e, key: kVTCompressionPropertyKey_MaxKeyFrameInterval, value: 30 as CFNumber)
VTSessionSetProperty(e, key: kVTCompressionPropertyKey_AverageBitRate, value: (w * h * 4) as CFNumber)
for i in 0..<n {
    let pts = CMTime(value: CMTimeValue(i), timescale: 30)
    st = VTCompressionSessionEncodeFrame(e, imageBuffer: makeFrame(i), presentationTimeStamp: pts, duration: .invalid,
                                         frameProperties: nil, infoFlagsOut: nil) { s, _, sb in
        if s == 0, let sb = sb { samples.append(sb) }
    }
    if st != 0 { die("encode \(st)") }
}
VTCompressionSessionCompleteFrames(e, untilPresentationTimeStamp: .invalid)

// ---- Annex B: parameter sets before each key frame, start codes instead of the 4-byte lengths ----
var out = Data()
let sc: [UInt8] = [0, 0, 0, 1]
for sb in samples {
    let att = CMSampleBufferGetSampleAttachmentsArray(sb, createIfNecessary: false) as? [[CFString: Any]]
    let key = !(att?.first?[kCMSampleAttachmentKey_NotSync] as? Bool ?? false)
    if key, let fd = CMSampleBufferGetFormatDescription(sb) {
        for k in 0..<2 {
            var p: UnsafePointer<UInt8>?; var sz = 0
            CMVideoFormatDescriptionGetH264ParameterSetAtIndex(fd, parameterSetIndex: k, parameterSetPointerOut: &p,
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
let oattr = [kCVPixelBufferPixelFormatTypeKey: kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange] as CFDictionary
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
            for r in 0..<(pl == 0 ? h : h / 2) { d.append(base + r * stride, count: w) }
        }
        CVPixelBufferUnlockBaseAddress(p, .readOnly)
        frames.append((pts.seconds, d))
    }
}
VTDecompressionSessionWaitForAsynchronousFrames(dec!)
frames.sort { $0.0 < $1.0 }
var ref = Data(); for f in frames { ref.append(f.1) }
try! ref.write(to: URL(fileURLWithPath: a[3]))
print("\(samples.count) samples, \(out.count) bytes of H.264, \(frames.count) reference frames \(w)x\(h)\(bframes ? " with B-frames" : "")")
