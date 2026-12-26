import Foundation
import SwiftUI

/// a camera of a window: the list of cameras, the connection, its settings and frames taken one after another
final class CameraLink: ObservableObject, @unchecked Sendable {
    @Published private(set) var list = CameraListing()
    @Published private(set) var listing = false
    @Published var cameraID: String { didSet { UserDefaults.standard.set(cameraID, forKey: key + ".camera") } }
    @Published private(set) var camera: CameraDevice?
    @Published private(set) var connecting = false
    @Published private(set) var controls: [CameraControl] = []
    @Published var exposure: Double {
        didSet {
            UserDefaults.standard.set(exposure, forKey: key + ".exposure")
            flags.setExposure(exposure)
        }
    }
    @Published private(set) var looping = false
    @Published private(set) var progress = 0.0
    @Published var status = ""

    /// a frame (main thread): the image and the time of its middle (unix seconds)
    var onFrame: ((AstroImage, Double) -> Void)?

    private let key: String
    private let queue: DispatchQueue
    private let flags = Flags()
    private var timer: Timer?

    private final class Flags: @unchecked Sendable {
        private let lock = NSLock()
        private var cancel = false, seconds = 1.0
        var cancelled: Bool { lock.lock(); defer { lock.unlock() }; return cancel }
        var exposure: Double { lock.lock(); defer { lock.unlock() }; return seconds }
        func setCancelled(_ v: Bool) { lock.lock(); cancel = v; lock.unlock() }
        func setExposure(_ v: Double) { lock.lock(); seconds = v; lock.unlock() }
    }

    init(key: String, defaultExposure: Double) {
        self.key = "AstroStudio." + key
        queue = DispatchQueue(label: "AstroStudio.\(key).camera", qos: .userInitiated)
        cameraID = UserDefaults.standard.string(forKey: "AstroStudio.\(key).camera") ?? ""
        exposure = UserDefaults.standard.object(forKey: "AstroStudio.\(key).exposure") as? Double ?? defaultExposure
        flags.setExposure(exposure)
    }

    /// the drivers' settings (those of the live stack window: INDI, the ZWO SDK) and the site
    static func configureDrivers() {
        let d = UserDefaults.standard
        let site = ObservingSites.shared.current
        var libs: [String] = []
        if let z = d.string(forKey: "AstroStudio.zwo.library"), !z.isEmpty { libs.append(z) }
        if let fw = Bundle.main.privateFrameworksPath { libs.append(fw + "/libASICamera2.dylib") }
        CameraDevice.configure(indi: d.bool(forKey: "AstroStudio.indi.enabled"), host: d.string(forKey: "AstroStudio.indi.host") ?? "localhost",
                               port: d.object(forKey: "AstroStudio.indi.port") as? Int ?? 7624, zwoLibraries: libs,
                               latitude: site.latitude, longitude: site.longitude)
    }

    var selected: CameraListing.Item? { list.cameras.first { $0.id == cameraID } }
    var isSimulator: Bool { camera?.item.driver == "simulator" }
    func control(_ id: String) -> CameraControl? { controls.first { $0.id == id } }
    var userControls: [CameraControl] { controls.filter { $0.id != "exposure" && !$0.id.hasPrefix("sim_") } }
    var simulatorControls: [CameraControl] { controls.filter { $0.id.hasPrefix("sim_") } }

    func refresh() {
        guard !listing else { return }
        listing = true
        Self.configureDrivers()
        DispatchQueue.global(qos: .userInitiated).async {
            let l = CameraDevice.list()
            DispatchQueue.main.async {
                self.listing = false
                self.list = l
                if !l.cameras.contains(where: { $0.id == self.cameraID }) {
                    // a polar camera: the simulator's pole view first when nothing was chosen
                    self.cameraID = l.cameras.first(where: { $0.id == "sim:polar" })?.id ?? l.cameras.first?.id ?? ""
                }
            }
        }
    }

    func connect(then: (() -> Void)? = nil) {
        guard let item = selected, !connecting else { return }
        disconnect()
        connecting = true
        status = L("%@ につないでいます…", item.name)
        Self.configureDrivers()
        queue.async {
            do {
                let d = try CameraDevice.open(item)
                let c = d.controls()
                DispatchQueue.main.async {
                    self.connecting = false
                    self.camera = d
                    self.controls = c
                    if let e = c.first(where: { $0.id == "exposure" }), self.exposure < e.min { self.exposure = e.min }
                    self.status = L("%@ につなぎました", d.item.name)
                    self.timer?.invalidate()
                    self.timer = Timer.scheduledTimer(withTimeInterval: 5, repeats: true) { [weak self] _ in self?.refreshControls() }
                    OpLog.write(L("カメラ"), L("接続: %@", d.item.name))
                    then?()
                }
            } catch {
                DispatchQueue.main.async {
                    self.connecting = false
                    self.status = L("つなげません: %@", error.localizedDescription)
                }
            }
        }
    }

    func disconnect() {
        stop()
        timer?.invalidate()
        timer = nil
        guard let c = camera else { return }
        camera = nil
        controls = []
        queue.async { withExtendedLifetime(c) {} }
        status = L("%@ を切り離しました", c.item.name)
    }

    func refreshControls() {
        guard let c = camera else { return }
        DispatchQueue.global(qos: .utility).async {
            let v = c.controls()
            DispatchQueue.main.async { if self.camera === c { self.controls = v } }
        }
    }

    func set(_ id: String, _ value: Double) {
        guard let c = camera else { return }
        if let i = controls.firstIndex(where: { $0.id == id }) { controls[i].value = value }
        OpLog.change(L("カメラ"), key: key + "." + id, L("カメラ: %@ = %@", id, value))
        DispatchQueue.global(qos: .userInitiated).async {
            var message: String?
            do { try c.set(id, value) } catch { message = L("設定できません: %@", error.localizedDescription) }
            let v = c.controls()
            DispatchQueue.main.async {
                if let message { self.status = message }
                if self.camera === c { self.controls = v }
            }
        }
    }

    /// frames one after another until stopped (each one goes to onFrame)
    func start() {
        guard let cam = camera, !looping else { return }
        flags.setCancelled(false)
        flags.setExposure(exposure)
        looping = true
        status = L("撮影中")
        let flags = self.flags
        queue.async {
            var message: String?
            while !flags.cancelled {
                let seconds = flags.exposure
                let started = Date().timeIntervalSince1970
                do {
                    let img = try cam.capture(seconds: seconds, dark: false, cancelled: { flags.cancelled }) { p in
                        DispatchQueue.main.async { self.progress = p }
                    }
                    let mid = started + seconds / 2
                    DispatchQueue.main.async { self.onFrame?(img, mid) }
                } catch is CancellationError {
                    break
                } catch {
                    message = L("撮影できません: ") + error.localizedDescription
                    break
                }
            }
            DispatchQueue.main.async {
                self.looping = false
                self.progress = 0
                self.status = message ?? L("止めました")
            }
        }
    }

    func stop() { flags.setCancelled(true) }
}

/// 極軸合わせ: the polar camera's frames are plate solved near the pole; the RA axis is found by turning the mount
/// (or taken from the last time), and the error is shown live while the bolts are turned. Also the pole star's
/// place for a polar scope reticle, and the drift method with the main telescope's camera.
final class PolarAlignModel: ObservableObject, @unchecked Sendable {
    enum Method: String, CaseIterable, Identifiable {
        case rotate, reticle, drift
        var id: String { rawValue }
        var label: String {
            switch self {
            case .rotate: return L("回転法")
            case .reticle: return L("極軸望遠鏡")
            case .drift: return L("ドリフト法")
            }
        }
        var title: String {
            switch self {
            case .rotate: return L("回転法（極軸カメラ・星の位置の解析）")
            case .reticle: return L("北極星の時角（極軸望遠鏡のスケール）")
            case .drift: return L("ドリフト法（主鏡筒のカメラ）")
            }
        }
    }

    enum Step: Int { case first, second, adjust }

    struct ErrorSample: Identifiable {
        let id: Int
        let time: Double
        let alt: Double
        let az: Double
        var total: Double { hypot(alt, az) }
    }

    enum DriftStep: Int { case star, calibrate, measure }

    struct DriftSample: Identifiable {
        let id: Int
        let minutes: Double
        let dec: Double  // ″ toward north
        let ra: Double   // ″ toward west
    }

    struct DriftMeasurement: Identifiable {
        let id = UUID()
        let hourAngle: Double
        let dec: Double
        let rate: Double  // ″/min
        let minutes: Double
    }

    let link = CameraLink(key: "polar", defaultExposure: 1)

    @Published var method: Method = Method(rawValue: UserDefaults.standard.string(forKey: "AstroStudio.polar.method") ?? "") ?? .rotate {
        didSet {
            UserDefaults.standard.set(method.rawValue, forKey: "AstroStudio.polar.method")
            OpLog.write(L("極軸合わせ"), L("方法: ") + method.title)
        }
    }

    // the picture
    @Published private(set) var picture: CGImage?
    @Published private(set) var pictureSize: CGSize = .zero
    @Published private(set) var frames = 0
    @Published var zoom = 1.0
    @Published var showStars = true

    // plate solving
    @Published var fov: Double = UserDefaults.standard.double(forKey: "AstroStudio.polar.fov") {  // degrees across (0: automatic)
        didSet { UserDefaults.standard.set(fov, forKey: "AstroStudio.polar.fov") }
    }
    @Published var refraction = UserDefaults.standard.object(forKey: "AstroStudio.polar.refraction") as? Bool ?? true {
        didSet {
            UserDefaults.standard.set(refraction, forKey: "AstroStudio.polar.refraction")
            recomputeError()
        }
    }
    @Published private(set) var solution: PolarSolution?
    @Published private(set) var solutionTime = 0.0
    @Published private(set) var solving = false
    @Published private(set) var solvedCount = 0
    @Published private(set) var failedInARow = 0
    private var learnedFov: Double?
    private var pending: (AstroImage, Double)?
    private let analysis = DispatchQueue(label: "AstroStudio.polar.analysis", qos: .userInitiated)
    private let render = DispatchQueue(label: "AstroStudio.polar.render", qos: .userInitiated)
    private var rendering = false
    private var nextRender: AstroImage?

    // the rotation method
    @Published private(set) var step: Step = .first
    @Published private(set) var first: PolarSolution?
    @Published private(set) var turned: Double?          // degrees from the first frame (live)
    @Published private(set) var turnedAxis: CGPoint?     // the axis the turn so far points at (live)
    @Published private(set) var axis: CGPoint?
    @Published private(set) var axisFromSaved = false
    @Published private(set) var error: PolarErrorInfo?
    @Published private(set) var history: [ErrorSample] = []
    private var sampleID = 0

    // the pole star / reticle
    @Published private(set) var poleStar: PoleStarInfo?
    @Published var reticleInverted = UserDefaults.standard.object(forKey: "AstroStudio.polar.inverted") as? Bool ?? true {
        didSet { UserDefaults.standard.set(reticleInverted, forKey: "AstroStudio.polar.inverted") }
    }
    @Published private(set) var now = Date()
    private var clock: Timer?

    // the drift method
    @Published private(set) var driftStep: DriftStep = .star
    @Published private(set) var stars: [DetectedStar] = []
    @Published private(set) var driftStar: CGPoint?
    @Published private(set) var lost = false
    @Published var driftHA = 0.0      // hour angle of the star (degrees, + west)
    @Published var driftDec = 0.0     // its declination
    @Published var mirrored = UserDefaults.standard.bool(forKey: "AstroStudio.polar.mirrored") {
        didSet { UserDefaults.standard.set(mirrored, forKey: "AstroStudio.polar.mirrored") }
    }
    @Published var manualScale = UserDefaults.standard.double(forKey: "AstroStudio.polar.scale") {  // ″/px (0: measured)
        didSet { UserDefaults.standard.set(manualScale, forKey: "AstroStudio.polar.scale") }
    }
    @Published private(set) var west: CGVector?        // the image direction of west (stars drift there untracked)
    @Published private(set) var measuredScale: Double?
    @Published private(set) var calibrating = false
    @Published private(set) var track: [DriftSample] = []
    @Published private(set) var rate: Double?          // ″/min (north +)
    @Published private(set) var measurements: [DriftMeasurement] = []
    private var calStart: (p: CGPoint, t: Double)?
    private var trackStart: (p: CGPoint, t: Double)?
    private var detecting = false
    private var driftID = 0

    @Published var status = ""

    init() {
        link.onFrame = { [weak self] img, t in self?.handle(img, time: t) }
        tick()
    }

    /// The clock (the time shown, the pole star's place) runs only while 極軸合わせ is on the screen: its change
    /// every second would otherwise work out the views that show the model again all the time (slow iPads).
    func runClock(_ on: Bool) {
        clock?.invalidate()
        clock = nil
        guard on else { return }
        tick()
        clock = Timer.scheduledTimer(withTimeInterval: 1, repeats: true) { [weak self] _ in self?.tick() }
    }

    var site: ObservingSite { ObservingSites.shared.current }

    private func tick() {
        now = Date()
        poleStar = PolarAlign.poleStar(time: now.timeIntervalSince1970, latitude: site.latitude, longitude: site.longitude)
    }

    // MARK: - frames

    private func handle(_ img: AstroImage, time: Double) {
        frames += 1
        show(img)
        switch method {
        case .rotate, .reticle: solve(img, time: time)
        case .drift: detect(img, time: time)
        }
    }

    private func show(_ img: AstroImage) {
        if rendering {
            nextRender = img
            return
        }
        rendering = true
        render.async {
            let cg = img.renderOverview(maxDimension: 2400, color: true, stretch: img.displayStretch(color: true, stretch: .automatic))
            DispatchQueue.main.async {
                self.rendering = false
                self.picture = cg
                self.pictureSize = img.pixelSize
                if let n = self.nextRender {
                    self.nextRender = nil
                    self.show(n)
                }
            }
        }
    }

    // MARK: - plate solving and the rotation method

    private func solve(_ img: AstroImage, time: Double) {
        if solving {
            pending = (img, time)  // the newest one waits
            return
        }
        solving = true
        let s = site
        var o: [String: Any] = ["time": time, "latitude": s.latitude, "longitude": s.longitude, "refraction": refraction ? 1 : 0]
        if fov > 0 { o["fov"] = fov } else if let l = learnedFov { o["fov"] = l }
        if let a = axis {
            o["axisX"] = Double(a.x)
            o["axisY"] = Double(a.y)
        }
        let hint = solution?.solved == true ? solution?.wcs : nil
        analysis.async {
            let r = PolarAlign.solve(img, options: o, hint: hint)
            DispatchQueue.main.async {
                self.solving = false
                self.solved(r, time: time)
                if let p = self.pending {
                    self.pending = nil
                    self.solve(p.0, time: p.1)
                }
            }
        }
    }

    private func solved(_ r: PolarSolution, time: Double) {
        guard r.solved, let wcs = r.wcs else {
            failedInARow += 1
            if failedInARow >= 2 { learnedFov = nil }  // the field of view may have changed
            solution = r.ok == 0 && solution?.solved == true && failedInARow < 3 ? solution : r
            status = r.message
            return
        }
        if failedInARow > 0 || solvedCount == 0 {
            OpLog.write(L("極軸合わせ"), String(format: L("解析: 星 %d 個、画角 %.2f°、%.2f″/px"), r.matched ?? 0, r.fov ?? 0, r.scale ?? 0))
        }
        failedInARow = 0
        solvedCount += 1
        if fov == 0 { learnedFov = r.fov }
        solution = r
        solutionTime = time
        status = String(format: L("星 %d 個で位置がわかりました（画角 %.2f°・%.1f″/px%@）"), r.matched ?? 0, r.fov ?? 0, r.scale ?? 0,
                        (r.mirrored ?? 0) != 0 ? L("・裏返し") : "")
        switch step {
        case .first:
            break
        case .second:
            if let f = first?.wcs, let a = PolarAlign.axis(f, wcs) {
                turned = a.angle
                turnedAxis = a.point
            } else {
                turned = nil
                turnedAxis = nil
            }
        case .adjust:
            if let e = r.error {
                error = e
                sampleID += 1
                history.append(ErrorSample(id: sampleID, time: time, alt: e.alt, az: e.az))
                if history.count > 400 { history.removeFirst(history.count - 400) }
            }
        }
    }

    /// the error again (refraction switched), from the last solution
    private func recomputeError() {
        guard step == .adjust, let a = axis, let w = solution?.wcs else { return }
        error = PolarAlign.error(w, axis: a, time: solutionTime, latitude: site.latitude, longitude: site.longitude, refraction: refraction)
    }

    func recordFirst() {
        guard let s = solution, s.solved else { return }
        first = s
        step = .second
        turned = nil
        OpLog.write(L("極軸合わせ"), L("回転法: 1 枚目を記録"))
        status = L("赤経軸を 60〜90° ほど回してください（どちら向きでも）")
    }

    /// enough of a turn to find the axis well
    var turnEnough: Bool { abs(turned ?? 0) >= 25 }

    func computeAxis() {
        guard let f = first?.wcs, let s = solution?.wcs, let a = PolarAlign.axis(f, s) else {
            status = L("軸を求められません。もう少し回してください")
            return
        }
        axis = a.point
        axisFromSaved = false
        step = .adjust
        history = []
        error = nil
        saveAxis(a.point)
        OpLog.write(L("極軸合わせ"), String(format: L("回転法: 赤経軸 %.1f, %.1f px（%.0f° 回転）"), a.point.x, a.point.y, a.angle))
        recomputeError()
        status = L("高度・方位のねじを回して、目標（◎）を軸（＋）に重ねてください")
    }

    func restart() {
        step = .first
        first = nil
        turned = nil
        turnedAxis = nil
        axis = nil
        error = nil
        history = []
        status = L("1 枚目：星が写ったら「この向きを記録」")
    }

    // the axis kept for each camera and size (a polar camera fixed on the mount: no turning next time)
    private var axisKey: String? {
        guard let c = link.camera else { return nil }
        return "AstroStudio.polar.axis.\(c.item.id).\(Int(pictureSize.width))x\(Int(pictureSize.height))"
    }

    private func saveAxis(_ p: CGPoint) {
        guard let k = axisKey else { return }
        UserDefaults.standard.set([Double(p.x), Double(p.y), Date().timeIntervalSince1970], forKey: k)
    }

    var savedAxis: (point: CGPoint, date: Date)? {
        guard let k = axisKey, let v = UserDefaults.standard.array(forKey: k) as? [Double], v.count >= 3 else { return nil }
        return (CGPoint(x: v[0], y: v[1]), Date(timeIntervalSince1970: v[2]))
    }

    func useSavedAxis() {
        guard let s = savedAxis else { return }
        axis = s.point
        axisFromSaved = true
        step = .adjust
        history = []
        error = nil
        OpLog.write(L("極軸合わせ"), L("保存した赤経軸を使う"))
        recomputeError()
        status = L("保存した軸の位置を使います。カメラを付け直したときは回転法でやり直してください")
    }

    /// the simulator's RA axis turned (practice)
    func simulatorTurn(_ degrees: Double) {
        let v = (link.control("sim_ra")?.value ?? 0) + degrees
        link.set("sim_ra", v > 180 ? v - 360 : v < -180 ? v + 360 : v)
    }

    var errorQuality: (text: String, color: Color) {
        guard let e = error else { return ("", .secondary) }
        switch e.total {
        case ..<1: return (L("とても良い（1′ 未満）"), .green)
        case ..<3: return (L("良い（3′ 未満）"), .green)
        case ..<10: return (L("まずまず（眼視・広角なら十分）"), .yellow)
        default: return (L("もっと合わせましょう"), .orange)
        }
    }

    // MARK: - drift

    private func detect(_ img: AstroImage, time: Double) {
        guard !detecting else { return }
        detecting = true
        analysis.async {
            let s = PolarAlign.stars(img, max: 150)
            DispatchQueue.main.async {
                self.detecting = false
                self.stars = s
                self.tracked(s, time: time)
            }
        }
    }

    private func tracked(_ s: [DetectedStar], time: Double) {
        guard !s.isEmpty else {
            lost = true
            return
        }
        if driftStar == nil {
            // the brightest unsaturated star not near the edge
            let w = Double(pictureSize.width), h = Double(pictureSize.height)
            let inner = s.filter { $0.peak < 0.85 && $0.x > w * 0.15 && $0.x < w * 0.85 && $0.y > h * 0.15 && $0.y < h * 0.85 }
            if let b = (inner.first ?? s.first) { driftStar = CGPoint(x: b.x, y: b.y) }
            return
        }
        guard let p = driftStar else { return }
        let fwhm = s.map(\.fwhm).sorted()[s.count / 2]
        let radius = max(12.0, fwhm * 4)
        let near = s.min { hypot($0.x - Double(p.x), $0.y - Double(p.y)) < hypot($1.x - Double(p.x), $1.y - Double(p.y)) }
        guard let n = near, hypot(n.x - Double(p.x), n.y - Double(p.y)) < radius else {
            lost = true
            return
        }
        lost = false
        let q = CGPoint(x: n.x, y: n.y)
        driftStar = q
        if calibrating, let c = calStart {
            let d = hypot(q.x - c.p.x, q.y - c.p.y)
            if d >= 40 { finishCalibration() }
        }
        if driftStep == .measure, let st = trackStart, let w = west {
            let north = northVector(w)
            let dx = Double(q.x - st.p.x), dy = Double(q.y - st.p.y)
            let sc = scale
            driftID += 1
            track.append(DriftSample(id: driftID, minutes: (time - st.t) / 60, dec: (dx * Double(north.dx) + dy * Double(north.dy)) * sc,
                                     ra: (dx * Double(w.dx) + dy * Double(w.dy)) * sc))
            rate = Self.slope(track)
        }
    }

    /// the image direction of north from that of west (turned 90°; the other way in a mirrored image)
    private func northVector(_ w: CGVector) -> CGVector {
        mirrored ? CGVector(dx: -w.dy, dy: w.dx) : CGVector(dx: w.dy, dy: -w.dx)
    }

    var scale: Double { manualScale > 0 ? manualScale : (measuredScale ?? 1) }

    private static func slope(_ t: [DriftSample]) -> Double? {
        guard t.count >= 3, let a = t.first, let b = t.last, b.minutes - a.minutes > 0.25 else { return nil }
        let n = Double(t.count)
        let mx = t.reduce(0) { $0 + $1.minutes } / n, my = t.reduce(0) { $0 + $1.dec } / n
        var sxy = 0.0, sxx = 0.0
        for s in t {
            sxy += (s.minutes - mx) * (s.dec - my)
            sxx += (s.minutes - mx) * (s.minutes - mx)
        }
        return sxx > 0 ? sxy / sxx : nil
    }

    /// a star chosen by clicking (the nearest detected one)
    func pickStar(_ p: CGPoint) {
        guard method == .drift else { return }
        let near = stars.min { hypot($0.x - Double(p.x), $0.y - Double(p.y)) < hypot($1.x - Double(p.x), $1.y - Double(p.y)) }
        if let n = near, hypot(n.x - Double(p.x), n.y - Double(p.y)) < 40 {
            driftStar = CGPoint(x: n.x, y: n.y)
        } else {
            driftStar = p
        }
        lost = false
        if driftStep == .measure { startMeasuring() }
    }

    func startCalibration() {
        guard let p = driftStar else { return }
        calibrating = true
        calStart = (p, Date().timeIntervalSince1970)
        driftStep = .calibrate
        if link.isSimulator { link.set("sim_track", 0) }
        status = L("追尾を止めてください。星が西へ流れる向きと速さを測ります（自動で終わります）")
        OpLog.write(L("極軸合わせ"), L("ドリフト法: 向きを測る"))
    }

    func finishCalibration() {
        guard calibrating, let c = calStart, let p = driftStar else { return }
        calibrating = false
        if link.isSimulator { link.set("sim_track", 1) }
        let dx = p.x - c.p.x, dy = p.y - c.p.y
        let d = hypot(dx, dy)
        let dt = Date().timeIntervalSince1970 - c.t
        guard d >= 5, dt > 1 else {
            status = L("星があまり動きませんでした。追尾を止めて、もう一度測ってください")
            driftStep = .star
            return
        }
        west = CGVector(dx: dx / d, dy: dy / d)
        // sidereal: 15.04″ per second at the equator
        measuredScale = 15.041 * cos(driftDec * .pi / 180) * dt / Double(d)
        status = String(format: L("向きがわかりました（%.2f″/px）。追尾をして、星を真ん中に戻してから「測り始める」"), measuredScale ?? 0)
        OpLog.write(L("極軸合わせ"), String(format: L("ドリフト法: 西 %.3f, %.3f  %.2f″/px"), Double(dx / d), Double(dy / d), measuredScale ?? 0))
        driftStep = .measure
        track = []
        rate = nil
        trackStart = nil
    }

    func startMeasuring() {
        guard let p = driftStar, west != nil else { return }
        trackStart = (p, Date().timeIntervalSince1970)
        track = []
        rate = nil
        status = L("赤緯方向のずれを測っています。2〜5 分ほど待ってください")
    }

    var measuring: Bool { trackStart != nil && driftStep == .measure }

    /// the error this drift tells (the larger of the two parts at this hour angle)
    var driftEstimate: (alt: Double?, az: Double?) {
        guard let r = rate else { return (nil, nil) }
        return Self.estimate([DriftMeasurement(hourAngle: driftHA, dec: driftDec, rate: r, minutes: track.last?.minutes ?? 0)] + measurements,
                             latitude: site.latitude)
    }

    func recordMeasurement() {
        guard let r = rate else { return }
        measurements.insert(DriftMeasurement(hourAngle: driftHA, dec: driftDec, rate: r, minutes: track.last?.minutes ?? 0), at: 0)
        OpLog.write(L("極軸合わせ"), String(format: L("ドリフト法: 時角 %.0f° 赤緯 %.0f° で %.2f″/分"), driftHA, driftDec, r))
        startMeasuring()
    }

    func clearMeasurements() { measurements = [] }

    /// least squares for the altitude and azimuth errors from drifts at different hour angles; one drift: only the
    /// part it is sensitive to (the other taken as 0)
    static func estimate(_ m: [DriftMeasurement], latitude: Double) -> (alt: Double?, az: Double?) {
        var rows: [(a: Double, z: Double, r: Double)] = []
        for x in m {
            let k = PolarAlign.driftCoefficients(hourAngle: x.hourAngle, dec: x.dec, latitude: latitude)
            rows.append((k.kAlt, k.kAz, x.rate - k.refraction))
        }
        guard let firstRow = rows.first else { return (nil, nil) }
        var saa = 0.0, saz = 0.0, szz = 0.0, sar = 0.0, szr = 0.0
        for r in rows {
            saa += r.a * r.a; saz += r.a * r.z; szz += r.z * r.z
            sar += r.a * r.r; szr += r.z * r.r
        }
        let det = saa * szz - saz * saz
        if rows.count >= 2, det > 0.02 * max(1e-9, saa * szz) {
            return ((sar * szz - szr * saz) / det, (szr * saa - sar * saz) / det)
        }
        if abs(firstRow.z) >= abs(firstRow.a) {
            return (nil, abs(firstRow.z) > 1e-6 ? firstRow.r / firstRow.z : nil)
        }
        return (abs(firstRow.a) > 1e-6 ? firstRow.r / firstRow.a : nil, nil)
    }

    func resetDrift() {
        calibrating = false
        calStart = nil
        trackStart = nil
        driftStep = .star
        track = []
        rate = nil
        west = nil
        measuredScale = nil
        if link.isSimulator { link.set("sim_track", 1) }
        status = L("星を選んでください（クリック）")
    }

    /// the simulator turned to a star field (practice of the drift method)
    func simulatorField(hourAngle: Double) {
        link.set("sim_view", 1)
        link.set("sim_ha", hourAngle)
        link.set("sim_dec", 0)
        link.set("sim_fov", 1.6)
        link.set("sim_track", 1)
        driftHA = hourAngle
        driftDec = 0
        driftStar = nil
        resetDrift()
    }

    func simulatorPole() {
        link.set("sim_view", 0)
        link.set("sim_fov", 11)
        link.set("sim_track", 1)
    }
}

/// angle texts: 12′34″
enum AngleText {
    static func arcmin(_ m: Double, signed: Bool = true) -> String {
        let s = abs(m) * 60
        let d = Int(s / 3600), mm = Int(s.truncatingRemainder(dividingBy: 3600) / 60), ss = Int(s.truncatingRemainder(dividingBy: 60).rounded(.down))
        let sign = signed ? (m < 0 ? "−" : "+") : ""
        if d > 0 { return sign + "\(d)°\(String(format: "%02d", mm))′" }
        return sign + "\(mm)′\(String(format: "%02d", ss))″"
    }

    static func hours(_ deg: Double) -> String {
        var h = deg / 15
        while h < 0 { h += 24 }
        while h >= 24 { h -= 24 }
        let m = Int(((h - floor(h)) * 60).rounded(.down)), s = Int(((h * 60 - floor(h * 60)) * 60).rounded(.down))
        return String(format: "%dh %02dm %02ds", Int(h), m, s)
    }
}
