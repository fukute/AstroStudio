import SwiftUI

/// Icon of each process (sequence boxes, workspace toolbar and menus)
func componentIcon(_ id: String) -> String { knownSymbol(componentSymbol(id)) }

/// a symbol this system does not have yet (macOS 12): a plain one
private func knownSymbol(_ name: String) -> String {
    #if os(macOS)
    if #available(macOS 13, *) { return name }
    return NSImage(systemSymbolName: name, accessibilityDescription: nil) == nil ? "slider.horizontal.3" : name
    #else
    return name
    #endif
}

private func componentSymbol(_ id: String) -> String {
    switch id {
    case "input.files": return "folder"
    case "input.image": return "photo"
    case "register.stars": return "scope"
    case "stack.integrate": return "square.stack.3d.up"
    case "color.debayer": return "circle.grid.cross"
    case "color.white_balance": return "thermometer.sun"
    case "color.camera_matrix": return "camera.aperture"
    case "color.bg_neutral": return "circle.lefthalf.filled"
    case "color.star_calibration": return "star.circle"
    case "color.scnr": return "leaf"
    case "color.hue": return "dial.medium"
    case "color.lab": return "paintpalette"
    case "color.matrix": return "square.grid.3x3"
    case "color.blue_halo": return "circle.dashed"
    case "tone.levels": return "slider.horizontal.3"
    case "tone.curves": return "point.topleft.down.curvedto.point.bottomright.up"
    case "tone.pinpoint": return "scope"
    case "tone.ddp": return "camera.metering.matrix"
    case "tone.autostretch": return "wand.and.rays"
    case "tone.arcsinh": return "function"
    case "tone.masked_stretch": return "theatermask.and.paintbrush"
    case "tone.lhe": return "square.grid.2x2"
    case "tone.hdr": return "sun.max"
    case "background.gradient": return "square.3.layers.3d.down.left"
    case "background.selfflat": return "camera.metering.center.weighted"
    case "filter.noise", "adjust.noise": return "aqi.low"
    case "filter.sharpen": return "triangle"
    case "filter.wavelet_sharpen": return "waveform.path"
    case "filter.star_sharpen": return "sparkle"
    case "filter.star_enhance": return "sparkles"
    case "filter.deconvolution": return "scope"
    case "mask.create": return "theatermasks"
    case "mask.clear": return "theatermasks.fill"
    case "geometry.crop": return "crop.rotate"
    case "snapshot.take": return "camera.viewfinder"
    case "blend.image": return "square.2.layers.3d"
    case "layer.group": return "square.3.layers.3d"
    case "math.pixel": return "function"
    case "repair.heal": return "bandage"
    case "repair.pixelmap": return "square.grid.3x3"
    case "input.channels": return "paintpalette"
    case "mask.shape": return "circle.dashed"
    case "adjust.white_balance": return "thermometer.sun.fill"
    case "adjust.vibrance": return "drop.halffull"
    case "adjust.dehaze": return "cloud.sun"
    case "adjust.clarity": return "circle.righthalf.filled"
    case "adjust.exposure": return "plusminus.circle"
    case "adjust.tone": return "sun.haze"
    case "adjust.lens": return "camera.metering.center.weighted"
    case "adjust.chromatic": return "rainbow"
    case "compose.blend": return "square.on.square"
    case "compose.remove_moving": return "figure.walk.motion"
    case "compose.motion": return "figure.run"
    case "compose.focus": return "camera.macro"
    case "compose.superres": return "plus.magnifyingglass"
    case "planetary.wavelet": return "waveform.path"
    case "color.rgb_align": return "square.3.layers.3d.down.right"
    default:
        if id.hasPrefix("output.") { return "square.and.arrow.down" }
        if id.hasPrefix("master.") { return "square.stack" }
        if id.hasPrefix("calib.") { return "wand.and.stars" }
        return "gearshape"
    }
}

func categoryIcon(_ category: String) -> String { knownSymbol(categorySymbol(category)) }

private func categorySymbol(_ category: String) -> String {
    switch category {
    case "階調": return "chart.xyaxis.line"
    case "カラー": return "paintpalette"
    case "背景": return "square.3.layers.3d.down.left"
    case "ノイズ・フィルタ": return "aqi.low"
    case "シャープ・星": return "sparkle"
    case "マスク": return "theatermasks"
    case "合成": return "square.stack.3d.up"
    case "基本補正": return "camera.filters"
    case "変形": return "crop.rotate"
    case "補修": return "bandage"
    case "演算・ブレンド": return "function"
    case "レンズ補正": return "camera.metering.center.weighted"
    case "月・惑星": return "moon.stars"
    default: return "slider.horizontal.3"
    }
}

/// Processes that can be applied to one image in the workspace (no calibration, no outputs)
enum WorkspaceCatalog {
    static func isApplicable(_ d: ComponentDescriptor) -> Bool {
        d.isTransform && !d.id.hasPrefix("calib.")
    }

    /// photo-style adjustments first (基本補正 also offers the tone curve), then the astro processes
    static var groups: [ComponentGroup] {
        var list: [ComponentGroup] = ComponentCatalog.byCategory.compactMap { g in
            var items = g.items.filter(isApplicable)
            if g.category == "基本補正", let curves = ComponentCatalog.find("tone.curves") {
                // 露出・コントラスト → ハイライト・シャドウ → カーブ の順
                let at = items.firstIndex(where: { $0.id == "adjust.tone" }).map { $0 + 1 } ?? items.count
                items.insert(curves, at: at)
            }
            return items.isEmpty ? nil : ComponentGroup(category: g.category, items: items)
        }
        let first = ["基本補正", "レンズ補正"] // i18n: key
        let head = first.compactMap { c in list.first(where: { $0.category == c }) }
        list.removeAll { first.contains($0.category) }
        return head + list
    }

    /// processes offered one by one in the workspace (masks and crop have their own tools)
    static var processGroups: [ComponentGroup] {
        groups.filter { $0.category != "マスク" && $0.category != "変形" }
    }

    /// multi-file composites (run with their own file list)
    static var composites: [ComponentDescriptor] {
        ComponentCatalog.all.filter { $0.id.hasPrefix("compose.") }
    }
}
