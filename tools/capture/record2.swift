// Records every window of one app to its own .mov at once, for two-screen footage (BLITZ_DS=1): top.mov and bottom.mov.
//
//   blitz_record2 --pid PID --out DIR [--seconds N] [--fps 60]
//
// The game's own window ("New Blitz...") is bottom.mov when --swapped (Swap Screens: the first window is the upper one
// unless swapped), see NAMES below: files are named by each window's title. Title bars are left out. Both files carry the
// app's sound and DIR/windows.json has each one's first frame (Unix ms), so an editor can line them up.
import AVFoundation
import Foundation
import ScreenCaptureKit

func fail(_ m: String) -> Never { FileHandle.standardError.write(("blitz_record2: " + m + "\n").data(using: .utf8)!); exit(1) }
var pid: pid_t = 0, dir = "", seconds = 0.0, fps: Int32 = 60
var it = CommandLine.arguments.dropFirst().makeIterator()
while let a = it.next() {
    switch a {
    case "--pid": pid = pid_t(it.next() ?? "") ?? 0
    case "--out": dir = it.next() ?? ""
    case "--seconds": seconds = Double(it.next() ?? "") ?? 0
    case "--fps": fps = Int32(it.next() ?? "") ?? 60
    default: fail("unknown argument \(a)")
    }
}
if pid == 0 || dir.isEmpty { fail("usage: blitz_record2 --pid PID --out DIR [--seconds N] [--fps 60]") }
try? FileManager.default.createDirectory(atPath: dir, withIntermediateDirectories: true)

var info: [String: [String: Any]] = [:]
let lock = NSLock()
final class One: NSObject, SCStreamDelegate, SCRecordingOutputDelegate {
    let name: String
    var stream: SCStream!, output: SCRecordingOutput!, finished = false
    init(_ n: String) { name = n }
    func recordingOutputDidStartRecording(_ o: SCRecordingOutput) {
        lock.lock(); defer { lock.unlock() }
        info[name]!["start_ms"] = Int64(Date().timeIntervalSince1970 * 1000)
        if let d = try? JSONSerialization.data(withJSONObject: info, options: [.prettyPrinted, .sortedKeys]) { try? d.write(to: URL(fileURLWithPath: dir + "/windows.json")) }
        print("recording \(name)")
    }
    func recordingOutput(_ o: SCRecordingOutput, didFailWithError e: Error) { print("\(name) failed: \(e.localizedDescription)"); finished = true }
    func recordingOutputDidFinishRecording(_ o: SCRecordingOutput) { finished = true }
    func stream(_ s: SCStream, didStopWithError e: Error) { print("\(name) stopped: \(e.localizedDescription)"); finished = true }
}
_ = CGMainDisplayID()  // sets up CoreGraphics before the first filter
let content = try await SCShareableContent.excludingDesktopWindows(true, onScreenWindowsOnly: true)
let windows = content.windows.filter { $0.owningApplication?.processID == pid && $0.windowLayer == 0 && $0.frame.width > 200 }
if windows.isEmpty { fail("app \(pid) has no window on screen") }
var all: [One] = []
for w in windows {
    let one = One((w.title ?? "").contains("BLITZ DS") ? "second_window" : "first_window")
    let filter = SCContentFilter(desktopIndependentWindow: w)
    let scale = CGFloat(filter.pointPixelScale), bar: CGFloat = 32  // SDL's title bar on this macOS
    let cfg = SCStreamConfiguration()
    let h = w.frame.height - bar
    cfg.sourceRect = CGRect(x: 0, y: bar, width: w.frame.width, height: h)
    cfg.width = Int((w.frame.width * scale).rounded()); cfg.height = Int((h * scale).rounded())
    cfg.minimumFrameInterval = CMTime(value: 1, timescale: fps)
    cfg.queueDepth = 8; cfg.showsCursor = false; cfg.ignoreShadowsSingleWindow = true
    cfg.capturesAudio = true; cfg.sampleRate = 48000; cfg.channelCount = 2
    info[one.name] = ["title": w.title ?? "", "width": cfg.width, "height": cfg.height, "fps": Int(fps)]
    let rc = SCRecordingOutputConfiguration()
    rc.outputURL = URL(fileURLWithPath: dir + "/" + one.name + ".mov"); rc.outputFileType = .mov; rc.videoCodecType = .hevc
    try? FileManager.default.removeItem(at: rc.outputURL)
    one.output = SCRecordingOutput(configuration: rc, delegate: one)
    one.stream = SCStream(filter: filter, configuration: cfg, delegate: one)
    try one.stream.addRecordingOutput(one.output)
    all.append(one)
}
for one in all { try await one.stream.startCapture() }
var stop = false
signal(SIGINT, SIG_IGN); signal(SIGTERM, SIG_IGN)
var sources: [DispatchSourceSignal] = []
for s in [SIGINT, SIGTERM] { let d = DispatchSource.makeSignalSource(signal: s, queue: .main); d.setEventHandler { stop = true }; d.resume(); sources.append(d) }
let began = Date()
while !stop && kill(pid, 0) == 0 && (seconds == 0 || Date().timeIntervalSince(began) < seconds) && !all.allSatisfy({ $0.finished }) { try await Task.sleep(nanoseconds: 100_000_000) }
for one in all where !one.finished { try? one.stream.removeRecordingOutput(one.output); try? await one.stream.stopCapture() }
for _ in 0..<50 where !all.allSatisfy({ $0.finished }) { try await Task.sleep(nanoseconds: 100_000_000) }
print("saved \(dir)")
exit(0)
