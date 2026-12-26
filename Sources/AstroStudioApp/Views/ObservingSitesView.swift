import MapKit
import SwiftUI
#if os(macOS)
import AppKit
#else
import UIKit
#endif

/// the site in use, chosen from the saved ones (and a button to edit them)
struct SitePicker: View {
    @ObservedObject var sites = ObservingSites.shared
    @State private var editing = false

    var body: some View {
        VStack(alignment: .leading, spacing: 4) {
            HStack {
                Label(L("撮影場所"), systemImage: "mappin.and.ellipse").font(.headline)
                Spacer()
                Button(L("編集…")) { editing = true }
            }
            Picker("", selection: Binding(get: { sites.current.id }, set: { sites.currentID = $0 })) {
                ForEach(sites.sites) { s in Text(s.name).tag(s.id) }
            }
            .labelsHidden()
            Text(sites.current.summary).font(.caption.monospacedDigit()).foregroundStyle(.secondary)
        }
        .sheet(isPresented: $editing) {
            ObservingSitesView().macMinSize(width: 880, height: 560)
        }
    }
}

/// the saved sites: a list, and the one selected on a map with its latitude, longitude and elevation
struct ObservingSitesView: View {
    @ObservedObject var sites = ObservingSites.shared
    @Environment(\.dismiss) private var dismiss
    @State private var selection: UUID?
    @State private var draft = ObservingSites.defaultSite
    @State private var search = ""
    @State private var results: [MKMapItem] = []
    @State private var searching = false
    @State private var latText = ""
    @State private var lonText = ""
    /// iPhone: the list or the map
    @State private var part = 1

    var body: some View {
        VStack(spacing: 0) {
            ToolColumns(split: "sites", left: ToolPart(title: L("場所の一覧"), minWidth: 220, idealWidth: 240, maxWidth: 320, pad: 250),
                        center: ToolPart(title: L("地図"), minWidth: 560), part: $part) {
                list
            } centerView: {
                editor
            }
            Divider()
            HStack {
                Text(L("極軸合わせ・FITS（SITELAT / SITELONG）・シミュレーターがこの場所を使います")).font(.caption).foregroundStyle(.secondary)
                Spacer()
                Button(L("閉じる")) { dismiss() }.keyboardShortcut(.defaultAction)
            }
            .padding(10)
        }
        .onAppear { select(sites.current.id) }
    }

    private var list: some View {
        VStack(spacing: 0) {
            List(selection: Binding(get: { selection }, set: { if let id = $0 { select(id) } })) {
                ForEach(sites.sites) { s in
                    VStack(alignment: .leading, spacing: 1) {
                        HStack {
                            Text(s.name)
                            if s.id == sites.currentID { Image(systemName: "checkmark").foregroundStyle(Color.accentColor) }
                        }
                        Text(String(format: "%.4f, %.4f", s.latitude, s.longitude)).font(.caption2.monospacedDigit()).foregroundStyle(.secondary)
                    }
                    .tag(s.id)
                    .onTapOnTouchScreen { select(s.id); part = 1 }
                }
            }
            HStack {
                Button {
                    var s = ObservingSite(name: L("新しい場所"), latitude: draft.latitude, longitude: draft.longitude, elevation: draft.elevation)
                    s.name = uniqueName(L("新しい場所"))
                    sites.add(s)
                    select(s.id)
                } label: { Image(systemName: "plus") }
                    .help(L("今の地図の位置で新しい場所を追加"))
                Button {
                    if let s = sites.sites.first(where: { $0.id == selection }) {
                        sites.remove(s)
                        select(sites.current.id)
                    }
                } label: { Image(systemName: "minus") }
                    .disabled(sites.sites.count <= 1)
                    .help(L("選んだ場所を削除"))
                Spacer()
            }
            .buttonStyle(.borderless)
            .padding(8)
        }
    }

    private var editor: some View {
        VStack(alignment: .leading, spacing: 10) {
            HStack {
                TextField(L("地名・住所で探す（例：富士山 五合目）"), text: $search)
                    .textFieldStyle(.roundedBorder)
                    .onSubmit { runSearch() }
                Button(L("探す")) { runSearch() }.disabled(search.isEmpty || searching)
                if searching { ProgressView().controlSize(.small) }
            }
            if !results.isEmpty {
                ScrollView {
                    VStack(alignment: .leading, spacing: 2) {
                        ForEach(Array(results.enumerated()), id: \.offset) { _, r in
                            Button {
                                let c = r.placemark.coordinate
                                setCoordinate(c.latitude, c.longitude)
                                if let n = r.name, !n.isEmpty { draft.name = n }
                                results = []
                                commit()
                            } label: {
                                VStack(alignment: .leading, spacing: 0) {
                                    Text(r.name ?? "").font(.callout)
                                    Text(r.placemark.title ?? "").font(.caption2).foregroundStyle(.secondary).lineLimit(1)
                                }
                                .frame(maxWidth: .infinity, alignment: .leading)
                            }
                            .buttonStyle(.plain)
                        }
                    }
                }
                .frame(maxHeight: 120)
            }
            SiteMapView(latitude: draft.latitude, longitude: draft.longitude, others: sites.sites.filter { $0.id != draft.id }) { lat, lon in
                setCoordinate(lat, lon)
                commit()
            }
            .frame(minHeight: 280)
            .clipShape(RoundedRectangle(cornerRadius: 6))
            #if os(macOS)
            Text(L("地図をクリックした所に場所を移します（ドラッグで移動、ピンチ・スクロールで拡大）")).font(.caption).foregroundStyle(.secondary)
            #else
            Text(L("地図を長押しした所に場所を移します（ドラッグで移動、ピンチで拡大）")).font(.caption).foregroundStyle(.secondary)
            #endif
            Grid(alignment: .leading, horizontalSpacing: 10, verticalSpacing: 6) {
                GridRow {
                    Text(L("名前"))
                    TextField("", text: $draft.name).textFieldStyle(.roundedBorder).onSubmit { commit() }
                }
                GridRow {
                    Text(L("緯度"))
                    HStack {
                        TextField(L("35.6812（南緯は −）"), text: $latText).textFieldStyle(.roundedBorder).frame(width: 160)
                            .onSubmit { parseFields() }
                        Text(draft.latitudeText).font(.caption).foregroundStyle(.secondary)
                    }
                }
                GridRow {
                    Text(L("経度"))
                    HStack {
                        TextField(L("139.7671（西経は −）"), text: $lonText).textFieldStyle(.roundedBorder).frame(width: 160)
                            .onSubmit { parseFields() }
                        Text(draft.longitudeText).font(.caption).foregroundStyle(.secondary)
                    }
                }
                GridRow {
                    Text(L("標高"))
                    HStack {
                        TextField("", value: $draft.elevation, format: .number.precision(.fractionLength(0)))
                            .textFieldStyle(.roundedBorder).frame(width: 90).onSubmit { commit() }
                        Text("m").font(.caption)
                    }
                }
                GridRow {
                    Text(L("メモ"))
                    TextField(L("駐車場・電源・方角の見え方など"), text: $draft.note).textFieldStyle(.roundedBorder).onSubmit { commit() }
                }
            }
            HStack {
                Button(L("この場所を使う")) {
                    commit()
                    sites.currentID = draft.id
                }
                .buttonStyle(.borderedProminent)
                .disabled(sites.currentID == draft.id)
                Button(L("変更を保存")) { parseFields(); commit() }
                Spacer()
                Text(L("緯度・経度は 35°40′52″ の形でも入力できます")).font(.caption2).foregroundStyle(.secondary)
            }
        }
        .padding(12)
    }

    private func select(_ id: UUID) {
        selection = id
        if let s = sites.sites.first(where: { $0.id == id }) {
            draft = s
            latText = String(format: "%.6f", s.latitude)
            lonText = String(format: "%.6f", s.longitude)
        }
    }

    private func setCoordinate(_ lat: Double, _ lon: Double) {
        draft.latitude = max(-90, min(90, lat))
        var l = lon
        while l > 180 { l -= 360 }
        while l < -180 { l += 360 }
        draft.longitude = l
        latText = String(format: "%.6f", draft.latitude)
        lonText = String(format: "%.6f", draft.longitude)
    }

    private func parseFields() {
        if let a = Self.parseAngle(latText), abs(a) <= 90 { draft.latitude = a }
        if let o = Self.parseAngle(lonText), abs(o) <= 180 { draft.longitude = o }
        setCoordinate(draft.latitude, draft.longitude)
    }

    private func commit() {
        if draft.name.trimmingCharacters(in: .whitespaces).isEmpty { draft.name = L("名前のない場所") }
        sites.update(draft)
    }

    private func uniqueName(_ base: String) -> String {
        var n = base, k = 2
        while sites.sites.contains(where: { $0.name == n }) {
            n = "\(base) \(k)"
            k += 1
        }
        return n
    }

    private func runSearch() {
        let q = search.trimmingCharacters(in: .whitespaces)
        guard !q.isEmpty else { return }
        searching = true
        let r = MKLocalSearch.Request()
        r.naturalLanguageQuery = q
        r.region = MKCoordinateRegion(center: CLLocationCoordinate2D(latitude: draft.latitude, longitude: draft.longitude),
                                      latitudinalMeters: 2_000_000, longitudinalMeters: 2_000_000)
        MKLocalSearch(request: r).start { response, _ in
            DispatchQueue.main.async {
                searching = false
                results = Array((response?.mapItems ?? []).prefix(8))
            }
        }
    }

    /// "35.6812", "-33.87", "35°40′52″", "35 40 52.3", "N35 40", "139:46:01 E"
    static func parseAngle(_ text: String) -> Double? {
        var t = text.uppercased().trimmingCharacters(in: .whitespaces)
        var sign = 1.0
        for (k, v) in [("S", -1.0), ("W", -1.0), ("南", -1.0), ("西", -1.0), ("N", 1.0), ("E", 1.0), ("北", 1.0), ("東", 1.0)] where t.contains(k) { // i18n: key
            sign = v
            t = t.replacingOccurrences(of: k, with: " ")
        }
        for c in ["緯", "経", "度", "°", "′", "'", "″", "\"", ":", "分", "秒", ","] { t = t.replacingOccurrences(of: c, with: " ") } // i18n: key
        if t.hasPrefix("-") {
            sign = -sign
            t.removeFirst()
        }
        let parts = t.split(separator: " ").compactMap { Double($0) }
        guard !parts.isEmpty, parts.count <= 3 else { return nil }
        var v = parts[0]
        if parts.count > 1 { v += parts[1] / 60 }
        if parts.count > 2 { v += parts[2] / 3600 }
        return sign * v
    }
}

/// a map (MapKit): the site's pin, the other sites, a click (iPhone / iPad: a long press) moves the pin
#if os(macOS)
typealias SiteMapRepresentable = NSViewRepresentable
#else
typealias SiteMapRepresentable = UIViewRepresentable
#endif

struct SiteMapView: SiteMapRepresentable {
    let latitude: Double
    let longitude: Double
    let others: [ObservingSite]
    let picked: (Double, Double) -> Void

    func makeCoordinator() -> Coordinator { Coordinator(self) }

    private func makeMap(context: Context) -> MKMapView {
        let m = MKMapView()
        m.delegate = context.coordinator
        m.showsScale = true
        m.showsCompass = true
        #if os(macOS)
        m.showsZoomControls = true
        let click = NSClickGestureRecognizer(target: context.coordinator, action: #selector(Coordinator.clicked(_:)))
        click.numberOfClicksRequired = 1
        click.delaysPrimaryMouseButtonEvents = false
        #else
        let click = UILongPressGestureRecognizer(target: context.coordinator, action: #selector(Coordinator.clicked(_:)))
        click.minimumPressDuration = 0.4
        #endif
        m.addGestureRecognizer(click)
        context.coordinator.map = m
        m.addAnnotation(context.coordinator.pin)
        m.setRegion(MKCoordinateRegion(center: CLLocationCoordinate2D(latitude: latitude, longitude: longitude),
                                       latitudinalMeters: 300_000, longitudinalMeters: 300_000), animated: false)
        return m
    }

    #if os(macOS)
    func makeNSView(context: Context) -> MKMapView { makeMap(context: context) }
    func updateNSView(_ m: MKMapView, context: Context) { update(m, context: context) }
    #else
    func makeUIView(context: Context) -> MKMapView { makeMap(context: context) }
    func updateUIView(_ m: MKMapView, context: Context) { update(m, context: context) }
    #endif

    private func update(_ m: MKMapView, context: Context) {
        let c = context.coordinator
        c.parent = self
        let coord = CLLocationCoordinate2D(latitude: latitude, longitude: longitude)
        if c.pin.coordinate.latitude != latitude || c.pin.coordinate.longitude != longitude {
            c.pin.coordinate = coord
            // keep it in view
            let p = m.convert(coord, toPointTo: m)
            if !m.bounds.insetBy(dx: 30, dy: 30).contains(p) { m.setCenter(coord, animated: true) }
        }
        let names = others.map { "\($0.id)" }
        if names != c.otherIDs {
            m.removeAnnotations(c.otherPins)
            c.otherPins = others.map {
                let a = MKPointAnnotation()
                a.coordinate = CLLocationCoordinate2D(latitude: $0.latitude, longitude: $0.longitude)
                a.title = $0.name
                return a
            }
            c.otherIDs = names
            m.addAnnotations(c.otherPins)
        }
    }

    final class Coordinator: NSObject, MKMapViewDelegate {
        var parent: SiteMapView
        weak var map: MKMapView?
        let pin = MKPointAnnotation()
        var otherPins: [MKPointAnnotation] = []
        var otherIDs: [String] = []

        init(_ p: SiteMapView) {
            parent = p
            super.init()
            pin.coordinate = CLLocationCoordinate2D(latitude: p.latitude, longitude: p.longitude)
            pin.title = L("撮影場所")
        }

        #if os(macOS)
        typealias Recognizer = NSClickGestureRecognizer
        #else
        typealias Recognizer = UILongPressGestureRecognizer
        #endif

        @objc func clicked(_ g: Recognizer) {
            #if os(iOS)
            guard g.state == .began else { return }
            #endif
            guard let m = map else { return }
            let c = m.convert(g.location(in: m), toCoordinateFrom: m)
            parent.picked(c.latitude, c.longitude)
        }

        func mapView(_ mapView: MKMapView, viewFor annotation: MKAnnotation) -> MKAnnotationView? {
            let main = annotation === pin
            let id = main ? "site" : "other"
            let v = (mapView.dequeueReusableAnnotationView(withIdentifier: id) as? MKMarkerAnnotationView)
                ?? MKMarkerAnnotationView(annotation: annotation, reuseIdentifier: id)
            v.annotation = annotation
            v.markerTintColor = main ? .systemRed : .systemGray
            #if os(macOS)
            v.glyphImage = NSImage(systemSymbolName: main ? "star.fill" : "mappin", accessibilityDescription: nil)
            #else
            v.glyphImage = UIImage(systemName: main ? "star.fill" : "mappin")
            #endif
            v.displayPriority = main ? .required : .defaultLow
            return v
        }
    }
}
