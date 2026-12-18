// h264mov: wrap an Annex B H.264 stream without B-frames (h264ref gen ... without "bframes") in a QuickTime movie, so
// that apps (QuickTime Player, Safari) can play it through VideoToolbox.
//   h264mov <in.h264> <out.mov> [fps]
import AVFoundation
import CoreMedia

let a = CommandLine.arguments
guard a.count >= 3 else { print("usage: h264mov <in.h264> <out.mov> [fps]"); exit(2) }
let fps = Int32(a.count > 3 ? Int(a[3]) ?? 30 : 30)
let data = [UInt8](try! Data(contentsOf: URL(fileURLWithPath: a[1])))

// NAL units of the Annex B stream
var nals: [ArraySlice<UInt8>] = []
var i = 0, start = -1
while i + 3 <= data.count {
    if data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 1 {
        if start >= 0 { var e = i; while e > start && data[e - 1] == 0 { e -= 1 }; nals.append(data[start..<e]) }
        i += 3; start = i
    } else { i += 1 }
}
if start >= 0 { nals.append(data[start..<data.count]) }

let sps = nals.first { ($0.first! & 31) == 7 }!, pps = nals.first { ($0.first! & 31) == 8 }!
var fmt: CMFormatDescription?
let spsA = Array(sps), ppsA = Array(pps)
spsA.withUnsafeBufferPointer { s in ppsA.withUnsafeBufferPointer { p in
    let ptrs = [s.baseAddress!, p.baseAddress!], sizes = [spsA.count, ppsA.count]
    _ = CMVideoFormatDescriptionCreateFromH264ParameterSets(allocator: nil, parameterSetCount: 2, parameterSetPointers: ptrs,
        parameterSetSizes: sizes, nalUnitHeaderLength: 4, formatDescriptionOut: &fmt)
} }

let url = URL(fileURLWithPath: a[2]); try? FileManager.default.removeItem(at: url)
let w = try! AVAssetWriter(outputURL: url, fileType: .mov)
let inp = AVAssetWriterInput(mediaType: .video, outputSettings: nil, sourceFormatHint: fmt)
w.add(inp); w.startWriting(); w.startSession(atSourceTime: .zero)

var n: Int64 = 0
func send(_ au: [UInt8], key: Bool) {
    var bb: CMBlockBuffer?
    let mem = UnsafeMutableRawPointer.allocate(byteCount: au.count, alignment: 16)
    mem.copyMemory(from: au, byteCount: au.count)
    CMBlockBufferCreateWithMemoryBlock(allocator: nil, memoryBlock: mem, blockLength: au.count, blockAllocator: kCFAllocatorMalloc,
                                       customBlockSource: nil, offsetToData: 0, dataLength: au.count, flags: 0, blockBufferOut: &bb)
    var t = CMSampleTimingInfo(duration: CMTime(value: 1, timescale: fps), presentationTimeStamp: CMTime(value: n, timescale: fps), decodeTimeStamp: .invalid)
    var size = au.count, sb: CMSampleBuffer?
    CMSampleBufferCreateReady(allocator: nil, dataBuffer: bb, formatDescription: fmt, sampleCount: 1, sampleTimingEntryCount: 1,
                              sampleTimingArray: &t, sampleSizeEntryCount: 1, sampleSizeArray: &size, sampleBufferOut: &sb)
    if !key, let att = CMSampleBufferGetSampleAttachmentsArray(sb!, createIfNecessary: true) as? [NSMutableDictionary] {
        att[0][kCMSampleAttachmentKey_NotSync] = true
    }
    while !inp.isReadyForMoreMediaData { usleep(1000) }
    inp.append(sb!); n += 1
}
var au: [UInt8] = [], key = false
for nal in nals {
    let t = nal.first! & 31
    guard t == 1 || t == 5 else { continue }
    if !au.isEmpty && nal.count > 1 && (nal[nal.startIndex + 1] & 0x80) != 0 { send(au, key: key); au = []; key = false }
    let l = UInt32(nal.count)
    au += [UInt8(l >> 24), UInt8((l >> 16) & 255), UInt8((l >> 8) & 255), UInt8(l & 255)] + nal
    if t == 5 { key = true }
}
if !au.isEmpty { send(au, key: key) }
inp.markAsFinished()
let sem = DispatchSemaphore(value: 0)
w.finishWriting { sem.signal() }
sem.wait()
print("\(n) samples -> \(a[2]) (\(w.status == .completed ? "ok" : "error: \(String(describing: w.error))"))")
