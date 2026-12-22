// Numero da maior janela de um processo: janela-id <pid>
import Foundation
import CoreGraphics
let pid = Int(CommandLine.arguments[1])!, l = CGWindowListCopyWindowInfo([.optionOnScreenOnly], kCGNullWindowID) as! [[String: Any]]
func area(_ w: [String: Any]) -> Double { let b = w["kCGWindowBounds"] as! [String: Any]; return (b["Width"] as! NSNumber).doubleValue * (b["Height"] as! NSNumber).doubleValue }
if let w = l.filter({ ($0["kCGWindowOwnerPID"] as! NSNumber).intValue == pid }).max(by: { area($0) < area($1) }) { print(w["kCGWindowNumber"]!) }
