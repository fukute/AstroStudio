import Foundation
import SwiftUI

/// an observing site: where the sky is seen from (polar alignment, FITS headers, the camera simulator)
struct ObservingSite: Codable, Identifiable, Hashable {
    var id = UUID()
    var name: String
    var latitude: Double      // degrees, north +
    var longitude: Double     // degrees, east +
    var elevation: Double = 0 // metres
    var note = ""

    var latitudeText: String { String(format: "%@ %.4f°", latitude >= 0 ? L("北緯") : L("南緯"), abs(latitude)) }
    var longitudeText: String { String(format: "%@ %.4f°", longitude >= 0 ? L("東経") : L("西経"), abs(longitude)) }
    var summary: String { latitudeText + "  " + longitudeText + (elevation != 0 ? String(format: L("  標高 %.0f m"), elevation) : "") }
}

/// the saved sites and the one in use (kept in the user defaults; shared by all windows)
final class ObservingSites: ObservableObject {
    static let shared = ObservingSites()

    @Published var sites: [ObservingSite] { didSet { save() } }
    @Published var currentID: UUID? { didSet { save() } }

    var current: ObservingSite {
        sites.first { $0.id == currentID } ?? sites.first ?? ObservingSites.defaultSite
    }

    static let defaultSite = ObservingSite(name: L("東京"), latitude: 35.6812, longitude: 139.7671, elevation: 40)
    private static let key = "AstroStudio.sites"
    private static let currentKey = "AstroStudio.sites.current"

    private init() {
        let d = UserDefaults.standard
        if let data = d.data(forKey: Self.key), let s = try? JSONDecoder().decode([ObservingSite].self, from: data), !s.isEmpty {
            sites = s
        } else {
            sites = [Self.defaultSite]
        }
        currentID = (d.string(forKey: Self.currentKey)).flatMap(UUID.init(uuidString:))
        if currentID == nil || !sites.contains(where: { $0.id == currentID }) { currentID = sites.first?.id }
    }

    private func save() {
        let d = UserDefaults.standard
        if let data = try? JSONEncoder().encode(sites) { d.set(data, forKey: Self.key) }
        d.set(currentID?.uuidString, forKey: Self.currentKey)
    }

    func add(_ s: ObservingSite) {
        sites.append(s)
        currentID = s.id
        OpLog.write(L("撮影場所"), L("追加: %@  %@", s.name, s.summary))
    }

    func update(_ s: ObservingSite) {
        if let i = sites.firstIndex(where: { $0.id == s.id }) { sites[i] = s }
    }

    func remove(_ s: ObservingSite) {
        guard sites.count > 1 else { return }
        sites.removeAll { $0.id == s.id }
        if currentID == s.id { currentID = sites.first?.id }
        OpLog.write(L("撮影場所"), L("削除: %@", s.name))
    }
}
