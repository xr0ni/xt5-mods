// LUT Converter: drag .cube files onto the window to make FUJIMOD/LUTS/LUT<n>.BIN for the MODS LUT row
// (mod/xt5-setup-category/lut.c). The conversion is a line-by-line port of tools/lut/xlut.py (build_nodes
// and pack), so the files are byte-identical to `python tools/lut/cube_to_xlut.py`.
//
// Command line (no window): LUTConverter --convert IN.cube OUT.BIN [--title NAME]
// README image: LUTConverter --snapshot OUT.png FOLDER a.cube b.cube ...
import AppKit

// MARK: - .cube -> XLUT (xlut.py)

let GRID = 17, NODES = 17 * 17 * 17, MAX_LANE = 8176

struct Cube {
    var size: Int
    var table: [(Double, Double, Double)]
    var lo = (0.0, 0.0, 0.0), hi = (1.0, 1.0, 1.0)
    var title = ""

    /// Trilinear lookup, input and output in the cube's own units (xlut.Cube.__call__).
    func lookup(_ r: Double, _ g: Double, _ b: Double) -> (Double, Double, Double) {
        let n = size - 1
        var idx = [0, 0, 0], frac = [0.0, 0.0, 0.0]
        let v = [r, g, b], l = [lo.0, lo.1, lo.2], h = [hi.0, hi.1, hi.2]
        for k in 0..<3 {
            var p = h[k] > l[k] ? (v[k] - l[k]) / (h[k] - l[k]) * Double(n) : 0.0
            p = min(max(p, 0.0), Double(n))
            let i = min(Int(p), n - 1)
            idx[k] = i
            frac[k] = p - Double(i)
        }
        var out = (0.0, 0.0, 0.0)
        for dr in 0...1 {
            let wr = dr == 1 ? frac[0] : 1 - frac[0]
            for dg in 0...1 {
                let wg = dg == 1 ? frac[1] : 1 - frac[1]
                for db in 0...1 {
                    let w = wr * wg * (db == 1 ? frac[2] : 1 - frac[2])
                    if w != 0 {
                        let e = table[(idx[0] + dr) + (idx[1] + dg) * size + (idx[2] + db) * size * size]
                        out.0 += w * e.0
                        out.1 += w * e.1
                        out.2 += w * e.2
                    }
                }
            }
        }
        return out
    }
}

enum CubeError: Error, CustomStringConvertible {
    case message(String)
    var description: String { if case .message(let m) = self { return m }; return "" }
}

func readCube(_ text: String, name: String) throws -> Cube {
    var size: Int? = nil
    var lo = (0.0, 0.0, 0.0), hi = (1.0, 1.0, 1.0)
    var title = ""
    var rows: [(Double, Double, Double)] = []
    for raw in text.split(omittingEmptySubsequences: false, whereSeparator: { $0.isNewline }) {
        let line = (raw.split(separator: "#", maxSplits: 1, omittingEmptySubsequences: false).first.map(String.init) ?? "")
            .trimmingCharacters(in: .whitespaces)
        if line.isEmpty { continue }
        let word = line.split(whereSeparator: { $0 == " " || $0 == "\t" }).map(String.init)
        let key = word[0].uppercased()
        func nums(_ a: Int, _ b: Int) throws -> [Double] {
            guard word.count >= b else { throw CubeError.message("\(name): short \(key) line") }
            return try word[a..<b].map { guard let d = Double($0) else { throw CubeError.message("\(name): bad number \($0)") }; return d }
        }
        if key == "TITLE" {
            title = String(line.dropFirst(5)).trimmingCharacters(in: .whitespaces).trimmingCharacters(in: CharacterSet(charactersIn: "\""))
        } else if key == "LUT_3D_SIZE" {
            guard word.count > 1, let s = Int(word[1]) else { throw CubeError.message("\(name): bad LUT_3D_SIZE") }
            size = s
        } else if key == "LUT_1D_SIZE" {
            throw CubeError.message("\(name): a 1D LUT; only 3D .cube files are supported")
        } else if key == "DOMAIN_MIN" {
            let v = try nums(1, 4); lo = (v[0], v[1], v[2])
        } else if key == "DOMAIN_MAX" {
            let v = try nums(1, 4); hi = (v[0], v[1], v[2])
        } else if key == "LUT_3D_INPUT_RANGE" {
            let v = try nums(1, 3); lo = (v[0], v[0], v[0]); hi = (v[1], v[1], v[1])
        } else if let c = key.first, c.isNumber || "-+.".contains(c) {
            let v = try nums(0, 3)
            rows.append((v[0], v[1], v[2]))
        }
    }
    guard let s = size, s >= 2 else { throw CubeError.message("\(name): no LUT_3D_SIZE") }
    guard rows.count == s * s * s else {
        throw CubeError.message("\(name): \(rows.count) rows for LUT_3D_SIZE \(s) (want \(s * s * s))")
    }
    return Cube(size: s, table: rows, lo: lo, hi: hi, title: title)
}

func yccToRgb(_ y: Double, _ cb: Double, _ cr: Double) -> [Double] {
    [y + 1.402 * (cr - 128), y - 0.344136 * (cb - 128) - 0.714136 * (cr - 128), y + 1.772 * (cb - 128)]
}

func rgbToYcc(_ r: Double, _ g: Double, _ b: Double) -> [Double] {
    [0.299 * r + 0.587 * g + 0.114 * b,
     128 - 0.168736 * r - 0.331264 * g + 0.5 * b,
     128 + 0.5 * r - 0.418688 * g - 0.081312 * b]
}

func buildNodes(_ cube: Cube) -> [UInt64] {
    let lo = [cube.lo.0, cube.lo.1, cube.lo.2], hi = [cube.hi.0, cube.hi.1, cube.hi.2]
    var nodes = [UInt64]()
    nodes.reserveCapacity(NODES)
    for iy in 0..<GRID {
        for ib in 0..<GRID {
            for ir in 0..<GRID {
                let ycc = [Double(iy) * 255.0 / Double(GRID - 1), Double(ib) * 255.0 / Double(GRID - 1),
                           Double(ir) * 255.0 / Double(GRID - 1)]
                let rgb = yccToRgb(ycc[0], ycc[1], ycc[2]).map { min(max($0, 0.0), 255.0) }
                let src = (0..<3).map { lo[$0] + rgb[$0] / 255.0 * (hi[$0] - lo[$0]) }
                let d = cube.lookup(src[0], src[1], src[2])
                let dst = [d.0, d.1, d.2]
                let out = (0..<3).map { hi[$0] > lo[$0] ? (dst[$0] - lo[$0]) / (hi[$0] - lo[$0]) * 255.0 : 0.0 }
                let before = rgbToYcc(rgb[0], rgb[1], rgb[2]), after = rgbToYcc(out[0], out[1], out[2])
                var word: UInt64 = 0
                for k in 0..<3 {
                    let v = ycc[k] + after[k] - before[k]
                    let lane = min(max(Int(((v + 128) * 16 + 0.5).rounded(.down)), 0), MAX_LANE)
                    word |= UInt64(lane) << UInt64(21 * k)
                }
                nodes.append(word)
            }
        }
    }
    return nodes
}

func pack(_ nodes: [UInt64], title: String) -> Data {
    var total: UInt64 = 0
    for w in nodes { total = (total + (w & 0xFFFF_FFFF) + (w >> 32)) & 0xFFFF_FFFF }
    var d = Data("XLUT".utf8)
    func le<T: FixedWidthInteger>(_ v: T) { withUnsafeBytes(of: v.littleEndian) { d.append(contentsOf: $0) } }
    le(UInt16(1)); le(UInt16(GRID)); le(UInt32(NODES)); le(UInt32(total))
    var t = Array(title.unicodeScalars.map { $0.isASCII ? UInt8($0.value) : UInt8(ascii: "?") }.prefix(31))
    t += [UInt8](repeating: 0, count: 32 - t.count)
    d.append(contentsOf: t)
    for w in nodes { le(w) }
    return d
}

/// xlut.clean_title: "Presetpro - Kodachrome 64.jpg" -> "Kodachrome 64".
func cleanTitle(_ s: String) -> String {
    var t = s
    if let r = t.range(of: " - "), r.lowerBound > t.startIndex,
       !t[r.upperBound...].trimmingCharacters(in: .whitespaces).isEmpty {
        t = String(t[r.upperBound...])
    }
    for e in [".jpg", ".jpeg", ".png", ".tif", ".tiff", ".cube"] where t.lowercased().hasSuffix(e) && t.count > e.count {
        t = String(t.dropLast(e.count))
        break
    }
    return t.trimmingCharacters(in: .whitespaces)
}

func loadCube(_ url: URL) throws -> Cube {
    guard let raw = try? Data(contentsOf: url) else { throw CubeError.message("\(url.lastPathComponent): cannot read") }
    return try readCube(String(decoding: raw, as: UTF8.self), name: url.lastPathComponent)
}

/// The name a file gets unless the user types another: the .cube's TITLE, else its file name, tidied.
func suggestedTitle(_ cube: Cube, _ url: URL) -> String {
    cleanTitle(cube.title.isEmpty ? url.deletingPathExtension().lastPathComponent : cube.title)
}

func convert(_ url: URL, title override: String? = nil) throws -> (Data, String, Int) {
    let cube = try loadCube(url)
    let title = override ?? suggestedTitle(cube, url)
    return (pack(buildNodes(cube), title: title), title, cube.size)
}

// MARK: - command line

let args = CommandLine.arguments
if args.count >= 4 && args[1] == "--convert" {
    let title = args.count >= 6 && args[4] == "--title" ? args[5] : nil
    do {
        let (data, t, size) = try convert(URL(fileURLWithPath: args[2]), title: title)
        try data.write(to: URL(fileURLWithPath: args[3]))
        print("\(args[3]): \(data.count) bytes, '\(t)' (from a \(size)^3 cube)")
        exit(0)
    } catch {
        FileHandle.standardError.write("\(error)\n".data(using: .utf8)!)
        exit(1)
    }
}

// MARK: - window

final class DropView: NSView {
    var onDrop: ([URL]) -> Void = { _ in }
    private var hovering = false { didSet { needsDisplay = true } }

    override init(frame: NSRect) {
        super.init(frame: frame)
        registerForDraggedTypes([.fileURL])
    }
    required init?(coder: NSCoder) { fatalError() }

    private func cubes(_ info: NSDraggingInfo) -> [URL] {
        let urls = info.draggingPasteboard.readObjects(forClasses: [NSURL.self],
                                                       options: [.urlReadingFileURLsOnly: true]) as? [URL] ?? []
        return urls.filter { $0.pathExtension.lowercased() == "cube" }
    }
    override func draggingEntered(_ sender: NSDraggingInfo) -> NSDragOperation {
        hovering = !cubes(sender).isEmpty
        return hovering ? .copy : []
    }
    override func draggingExited(_ sender: NSDraggingInfo?) { hovering = false }
    override func performDragOperation(_ sender: NSDraggingInfo) -> Bool {
        hovering = false
        let urls = cubes(sender)
        if urls.isEmpty { return false }
        onDrop(urls)
        return true
    }
    override func draw(_ dirtyRect: NSRect) {
        let r = bounds.insetBy(dx: 6, dy: 6)
        let path = NSBezierPath(roundedRect: r, xRadius: 14, yRadius: 14)
        (hovering ? NSColor.controlAccentColor.withAlphaComponent(0.12) : NSColor.quaternaryLabelColor.withAlphaComponent(0.06)).setFill()
        path.fill()
        path.lineWidth = 2
        path.setLineDash([8, 6], count: 2, phase: 0)
        (hovering ? NSColor.controlAccentColor : NSColor.tertiaryLabelColor).setStroke()
        path.stroke()
        let p = NSMutableParagraphStyle(); p.alignment = .center
        let big: [NSAttributedString.Key: Any] = [.font: NSFont.systemFont(ofSize: 20, weight: .semibold),
                                                  .foregroundColor: NSColor.labelColor, .paragraphStyle: p]
        let small: [NSAttributedString.Key: Any] = [.font: NSFont.systemFont(ofSize: 12),
                                                    .foregroundColor: NSColor.secondaryLabelColor, .paragraphStyle: p]
        ("Drop .cube files here" as NSString).draw(in: NSRect(x: r.minX, y: r.midY - 2, width: r.width, height: 28), withAttributes: big)
        ("Several files fill consecutive slots, starting at the slot below" as NSString)
            .draw(in: NSRect(x: r.minX, y: r.midY - 28, width: r.width, height: 18), withAttributes: small)
    }
}

final class AppDelegate: NSObject, NSApplicationDelegate {
    var window: NSWindow!
    let slot = NSPopUpButton(), dest = NSPopUpButton()
    let status = NSTextField(wrappingLabelWithString: "")
    var folder: URL? = nil                     // a folder chosen with "Choose Folder…"

    func applicationDidFinishLaunching(_ n: Notification) {
        window = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 520, height: 420),
                          styleMask: [.titled, .closable, .miniaturizable], backing: .buffered, defer: false)
        window.title = "LUT Converter"
        window.center()
        let v = window.contentView!

        let drop = DropView(frame: NSRect(x: 20, y: 170, width: 480, height: 230))
        drop.onDrop = { [weak self] in self?.convertAll($0) }
        v.addSubview(drop)

        let slotLabel = NSTextField(labelWithString: "Slot")
        slotLabel.frame = NSRect(x: 24, y: 132, width: 90, height: 20)
        v.addSubview(slotLabel)
        slot.frame = NSRect(x: 118, y: 126, width: 120, height: 28)
        slot.addItems(withTitles: (1...7).map { "LUT \($0)" })
        v.addSubview(slot)

        let destLabel = NSTextField(labelWithString: "Save to")
        destLabel.frame = NSRect(x: 24, y: 96, width: 90, height: 20)
        v.addSubview(destLabel)
        dest.frame = NSRect(x: 118, y: 90, width: 382, height: 28)
        dest.target = self
        dest.action = #selector(destChanged)
        v.addSubview(dest)

        status.frame = NSRect(x: 24, y: 14, width: 472, height: 70)
        status.textColor = .secondaryLabelColor
        status.font = .systemFont(ofSize: 12)
        v.addSubview(status)

        refreshDestinations()
        // --snapshot OUT.png FOLDER a.cube...: convert into FOLDER, render the window to OUT.png, quit (README image).
        if args.count >= 4 && args[1] == "--snapshot" {
            askNames = false
            folder = URL(fileURLWithPath: args[3])
            refreshDestinations()
            if let i = dest.itemArray.firstIndex(where: { ($0.representedObject as? URL) == folder }) { dest.selectItem(at: i) }
            convertAll(args.dropFirst(4).map { URL(fileURLWithPath: $0) })
            window.appearance = NSAppearance(named: .darkAqua)
            window.makeKeyAndOrderFront(nil)
            DispatchQueue.main.asyncAfter(deadline: .now() + 1.0) {
                let frame = v.superview ?? v               // include the title bar
                frame.displayIfNeeded()
                if let rep = frame.bitmapImageRepForCachingDisplay(in: frame.bounds) {
                    frame.cacheDisplay(in: frame.bounds, to: rep)
                    try? rep.representation(using: .png, properties: [:])?.write(to: URL(fileURLWithPath: args[2]))
                }
                exit(0)
            }
            return
        }
        let ws = NSWorkspace.shared.notificationCenter
        ws.addObserver(self, selector: #selector(volumesChanged), name: NSWorkspace.didMountNotification, object: nil)
        ws.addObserver(self, selector: #selector(volumesChanged), name: NSWorkspace.didUnmountNotification, object: nil)
        window.makeKeyAndOrderFront(nil)
        NSApp.activate(ignoringOtherApps: true)
    }

    func applicationShouldTerminateAfterLastWindowClosed(_ s: NSApplication) -> Bool { true }

    /// Mounted volumes with a FUJIMOD folder at their root: the camera's SD card.
    func cards() -> [URL] {
        let vols = FileManager.default.mountedVolumeURLs(includingResourceValuesForKeys: nil, options: [.skipHiddenVolumes]) ?? []
        return vols.filter {
            var dir: ObjCBool = false
            return FileManager.default.fileExists(atPath: $0.appendingPathComponent("FUJIMOD").path, isDirectory: &dir) && dir.boolValue
        }
    }

    @objc func volumesChanged(_ n: Notification) { refreshDestinations() }

    func refreshDestinations() {
        dest.removeAllItems()
        for c in cards() {
            dest.addItem(withTitle: "SD card “\(c.lastPathComponent)”  →  FUJIMOD/LUTS")
            dest.lastItem?.representedObject = c
        }
        if let f = folder {
            dest.addItem(withTitle: "\(f.lastPathComponent)  →  FUJIMOD/LUTS")
            dest.lastItem?.representedObject = f
        }
        dest.addItem(withTitle: "Choose Folder…")
        if dest.numberOfItems == 1 {
            status.stringValue = "No SD card with a FUJIMOD folder found. Insert the card, or choose a folder."
        } else if status.stringValue.hasPrefix("No SD card") {
            status.stringValue = ""
        }
    }

    @objc func destChanged() {
        guard dest.selectedItem?.representedObject == nil else { return }
        let panel = NSOpenPanel()
        panel.canChooseDirectories = true
        panel.canChooseFiles = false
        panel.prompt = "Use Folder"
        panel.message = "LUT files go to FUJIMOD/LUTS inside the folder you choose (the SD card's root)."
        if panel.runModal() == .OK, let u = panel.url { folder = u }
        refreshDestinations()
        if let f = folder, let i = dest.itemArray.firstIndex(where: { ($0.representedObject as? URL) == f }) {
            dest.selectItem(at: i)
        }
    }

    /// Ask for the name shown in the MODS menu; nil = skip this file.
    func askName(_ suggested: String, slot: Int, file: String) -> String? {
        let a = NSAlert()
        a.messageText = "Name for LUT \(slot)"
        a.informativeText = "\(file)\n\nShown in the MODS menu as \"\(slot): NAME\". About 20 characters fit."
        let f = NSTextField(frame: NSRect(x: 0, y: 0, width: 280, height: 24))
        f.stringValue = suggested
        a.accessoryView = f
        a.addButton(withTitle: "Save")
        a.addButton(withTitle: "Skip")
        a.window.initialFirstResponder = f
        guard a.runModal() == .alertFirstButtonReturn else { return nil }
        let t = f.stringValue.trimmingCharacters(in: .whitespaces)
        return t.isEmpty ? suggested : String(t.prefix(31))
    }

    var askNames = true                        // off for --snapshot

    func convertAll(_ urls: [URL]) {
        guard let root = dest.selectedItem?.representedObject as? URL else {
            status.stringValue = "Choose where to save first (insert the SD card, or Choose Folder…)."
            return
        }
        let luts = root.appendingPathComponent("FUJIMOD").appendingPathComponent("LUTS")
        do {
            try FileManager.default.createDirectory(at: luts, withIntermediateDirectories: true)
        } catch {
            status.stringValue = "Cannot create \(luts.path): \(error.localizedDescription)"
            return
        }
        var first = slot.indexOfSelectedItem + 1
        var lines: [String] = []
        for u in urls.sorted(by: { $0.lastPathComponent.localizedStandardCompare($1.lastPathComponent) == .orderedAscending }) {
            if first > 7 { lines.append("\(u.lastPathComponent): skipped (only slots 1–7)"); continue }
            do {
                let cube = try loadCube(u)
                var name = suggestedTitle(cube, u)
                if askNames {
                    guard let typed = askName(name, slot: first, file: u.lastPathComponent) else {
                        lines.append("\(u.lastPathComponent): skipped"); continue
                    }
                    name = typed
                }
                let data = pack(buildNodes(cube), title: name), title = name
                try data.write(to: luts.appendingPathComponent("LUT\(first).BIN"))
                lines.append("LUT \(first)  ←  \(title)")
                first += 1
            } catch {
                lines.append("\(error)")
            }
        }
        status.stringValue = lines.joined(separator: "\n") + "\nIn the MODS menu: TONE → LUT."
        if first <= 7 { slot.selectItem(at: first - 1) }
    }
}

let app = NSApplication.shared
let delegate = AppDelegate()
app.delegate = delegate
app.setActivationPolicy(.regular)
app.run()
