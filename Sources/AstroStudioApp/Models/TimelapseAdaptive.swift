import Foundation

// Adjustments that measure the whole photo (the model of the background of カブリ補正（自動）, the colour of
// the haze of 霞の除去, the statistics of automatic stretches …) measure every photo anew: the small
// differences from photo to photo (the stars, the Milky Way and the clouds move, the noise) make the video
// flicker even when the photos themselves do not. Their measurements are kept per photo and smoothed over
// the neighbouring photos; the photo preview, the video preview and the export use the smoothed ones.

/// the measurements of one photo and what they were measured with
struct TLAdaptive: Codable, Equatable {
    var sig: String                  // the recipe of the photo (and the development, the framing)
    var ev: Double                   // the exposure offset of the photo (deflicker, Auto Transition, Holy Grail)
    var values: [String: [Double]]   // "<step>#<n>" -> numbers (the core)
}

enum TLAdaptiveMeasures {
    /// a measurement stays usable while the exposure of the photo changed less than this (EV)
    static let evTolerance = 0.15

    /// FNV-1a, 64 bit (stable from run to run, unlike Hasher)
    static func hash(_ s: String) -> String {
        var h: UInt64 = 0xcbf2_9ce4_8422_2325
        for b in s.utf8 {
            h ^= UInt64(b)
            h = h &* 0x0000_0100_0000_01b3
        }
        return String(h, radix: 16)
    }

    /// what every photo shares: the development, the framing and the ground (no background samples there)
    static func shared(_ p: TLProject, crop: [String: String]) -> String {
        let d = p.develop
        let c = crop.sorted { $0.key < $1.key }.map { "\($0.key)=\($0.value)" }.joined(separator: ";")
        let g = p.ground.map { $0.map { String(format: "%.4f", $0) }.joined(separator: ",") }.joined(separator: ";")
        return "\(d.debayer)|\(d.wb)|\(d.matrix)|\(d.highlights)|\(d.fast)|\(c)" + (g.isEmpty ? "" : "|ground " + g)
    }

    static func signature(_ p: TLProject, shared: String, at i: Int) -> String {
        hash(shared + "|" + p.stepsJSON(at: i))
    }

    static func isValid(_ e: TLAdaptive?, plan: TLRenderPlan, shared: String, at i: Int) -> Bool {
        guard let e else { return false }
        return abs(e.ev - plan.offset(i)) <= evTolerance && e.sig == signature(plan.project, shared: shared, at: i)
    }

    /// measured only every n-th photo (the setting; 0: automatic, from the width of the smoothing). The core joins
    /// the photos between with the line between their neighbours before smoothing: with a wide smoothing the
    /// result is the same, and the measuring before an export takes a fraction of the time
    static func interval(_ p: TLProject) -> Int {
        p.deflicker.measureEvery > 0 ? p.deflicker.measureEvery : autoInterval(p.deflicker.smoothWindow)
    }
    static func autoInterval(_ window: Int) -> Int { max(1, min(8, window / 8)) }

    /// every n-th of the photos (by their number), and the first and the last
    static func thinned(_ photos: [Int], every n: Int) -> [Int] {
        guard n > 1, let first = photos.first, let last = photos.last else { return photos }
        return photos.filter { $0 % n == 0 || $0 == first || $0 == last }
    }

    /// the photos (of `photos`) that have no usable measurement
    static func missing(_ plan: TLRenderPlan, photos: [Int]) -> [Int] {
        let sh = shared(plan.project, crop: plan.crop)
        return photos.filter { i in
            i < plan.frames.count && !isValid(plan.project.adaptive[plan.frames[i].name], plan: plan, shared: sh, at: i)
        }
    }

    /// the usable measurements of all photos (nil: none)
    static func usable(_ plan: TLRenderPlan) -> [[String: [Double]]?] {
        let sh = shared(plan.project, crop: plan.crop)
        return plan.frames.indices.map { i in
            let e = plan.project.adaptive[plan.frames[i].name]
            return isValid(e, plan: plan, shared: sh, at: i) ? e?.values : nil
        }
    }

    /// the smoothed measurements of every photo (empty when smoothing is off)
    static func smoothed(_ plan: TLRenderPlan) -> [[String: [Double]]?] {
        guard plan.project.deflicker.smoothAdjust else { return [] }
        let u = usable(plan)
        guard u.contains(where: { $0 != nil }) else { return [] }
        return AstroImage.smoothTimelapseMeasures(u, window: max(1, plan.project.deflicker.smoothWindow))
    }

    /// the smoothed measurements of photo i only (the photo preview: just its neighbours)
    static func smoothed(_ plan: TLRenderPlan, at i: Int) -> [String: [Double]]? {
        guard plan.project.deflicker.smoothAdjust, i >= 0, i < plan.frames.count else { return nil }
        let half = max(0, plan.project.deflicker.smoothWindow / 2)
        let lo = max(0, i - half), hi = min(plan.frames.count - 1, i + half)
        let sh = shared(plan.project, crop: plan.crop)
        let part: [[String: [Double]]?] = (lo...hi).map { j in
            let e = plan.project.adaptive[plan.frames[j].name]
            return isValid(e, plan: plan, shared: sh, at: j) ? e?.values : nil
        }
        guard part.contains(where: { $0 != nil }) else { return nil }
        // (the window centred on i: the same values as the whole list gives for i)
        let r = AstroImage.smoothTimelapseMeasures(part, window: 2 * half + 1)
        return i - lo < r.count ? r[i - lo] : nil
    }

    /// measures the photos (small, through the recipe) on several threads; progress(done, total).
    /// 中止: what was measured so far (cancelled true)
    static func measure(_ plan: TLRenderPlan, photos: [Int], token: CancelToken,
                        progress: @escaping (Int, Int) -> Void) throws -> (values: [String: TLAdaptive], cancelled: Bool) {
        guard !photos.isEmpty else { return ([:], false) }
        let sh = shared(plan.project, crop: plan.crop)
        let concurrency = TLParallel.concurrency(perItemMB: plan.frameMB(previewSide: 640), light: true)
        var out: [String: TLAdaptive] = [:]
        do {
            try TLParallel.ordered(count: photos.count, concurrency: concurrency, token: token, produce: { k -> [String: [Double]] in
                try plan.renderMeasure(photos[k])
            }, consume: { k, values in
                let i = photos[k]
                out[plan.frames[i].name] = TLAdaptive(sig: signature(plan.project, shared: sh, at: i), ev: plan.offset(i), values: values)
                progress(k + 1, photos.count)
            })
        } catch is CancellationError {
            return (out, true)
        }
        return (out, false)
    }

    /// before a video preview / an export: the photos of the video (and their neighbours, which the smoothing
    /// uses) without usable measurements are measured first; the plan gets the smoothed measurements.
    /// Returns the plan and the new measurements (for the project).
    static func prepare(_ plan: TLRenderPlan, photos: [Int], token: CancelToken,
                        progress: @escaping (Int, Int) -> Void) -> (plan: TLRenderPlan, fresh: [String: TLAdaptive], failure: String?) {
        guard plan.project.deflicker.smoothAdjust, !photos.isEmpty, !measuringSteps(plan.project).isEmpty else { return (plan, [:], nil) }
        var p = plan
        var fresh: [String: TLAdaptive] = [:]
        var failure: String?
        let half = max(0, plan.project.deflicker.smoothWindow / 2)
        var wanted = Set<Int>()
        for i in photos where i >= 0 && i < plan.frames.count {
            for j in max(0, i - half)...min(plan.frames.count - 1, i + half) { wanted.insert(j) }
        }
        let need = missing(plan, photos: thinned(wanted.sorted(), every: interval(plan.project)))
        if !need.isEmpty {
            do {
                let r = try measure(plan, photos: need, token: token, progress: progress)
                fresh = r.values
                for (k, v) in fresh { p.project.adaptive[k] = v }
            } catch {
                failure = error.localizedDescription  // (the video is made without the smoothing of the missing photos)
            }
        }
        p.measures = smoothed(p)
        return (p, fresh, failure)
    }

    // MARK: which steps measure the whole photo

    private static let lock = NSLock()
    private static var probes: [String: (count: Int, unsmoothable: Int)] = [:]

    /// whether a step (with these parameters) measures the whole photo (the core tries it on a small picture)
    static func probe(_ componentId: String, params: [String: String]) -> (count: Int, unsmoothable: Int) {
        let key = componentId + "|" + params.sorted { $0.key < $1.key }.map { "\($0.key)=\($0.value)" }.joined(separator: ";")
        lock.lock()
        if let v = probes[key] {
            lock.unlock()
            return v
        }
        lock.unlock()
        let json = TLRenderPlan.json(["id": componentId, "params": params])
        let v = AstroImage.timelapseStepMeasures(json)
        lock.lock()
        if probes.count > 2000 { probes.removeAll() }
        probes[key] = v
        lock.unlock()
        return v
    }

    /// the enabled steps that measure the whole photo (at the first photo or any keyframe)
    static func measuringSteps(_ p: TLProject) -> [TLStep] {
        let at = Set([0] + p.keyframes.map(\.frame))
        return p.steps.filter { s in
            s.enabled && at.contains { f in probe(s.componentId, params: p.params(at: f)[s.key] ?? [:]).count > 0 }
        }
    }
}
