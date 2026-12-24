#if os(macOS)
import AppKit
#endif
import Foundation
#if canImport(AstroCore)
import AstroCore  // Swift Package build (Xcode: the bridging header)
#endif

/// The language of the app: its texts are written in Japanese; L("…") gives them in the language in use
/// (English: Localization_en.swift, made by tools/i18n_app.py). Chosen in the menu (Language / 言語);
/// "System" follows macOS (Japanese when it is the first language, English otherwise). It takes effect at
/// the next start, for the app and the core (as_set_language).
enum AppLanguage: String, CaseIterable, Identifiable {
    case system, japanese = "ja", english = "en"

    var id: String { rawValue }
    static let defaultsKey = "AstroStudio.language"

    /// the choice in the menu
    static var choice: AppLanguage {
        get { AppLanguage(rawValue: UserDefaults.standard.string(forKey: defaultsKey) ?? "") ?? .system }
        set {
            UserDefaults.standard.set(newValue.rawValue, forKey: defaultsKey)
            // the system's own texts (menus of macOS, panels) follow the app's languages
            if newValue == .system {
                UserDefaults.standard.removeObject(forKey: "AppleLanguages")
            } else {
                UserDefaults.standard.set([newValue.rawValue], forKey: "AppleLanguages")
            }
        }
    }

    /// in use: decided once, when the app starts
    static let current: AppLanguage = {
        switch choice {
        case .japanese, .english: return choice
        case .system:
            let first = Locale.preferredLanguages.first ?? "en"
            return first.hasPrefix("ja") ? .japanese : .english
        }
    }()

    static var isEnglish: Bool { current == .english }

    /// the menu item (in both languages, so that it can be found in either)
    var menuTitle: String {
        switch self {
        case .system: return "System / システム"
        case .japanese: return "日本語"
        case .english: return "English"
        }
    }

    /// at the start, before the core is used
    static func start() {
        _ = as_set_language(isEnglish ? "en" : "ja")
    }

    /// chosen in the menu: asks to restart
    static func choose(_ l: AppLanguage) {
        guard l != choice else { return }
        choice = l
        #if os(macOS)
        let alert = NSAlert()
        alert.messageText = "Restart AstroStudio to change the language.\nAstroStudio を再起動すると言語が切り替わります。"
        alert.addButton(withTitle: "Restart / 再起動")
        alert.addButton(withTitle: "Later / あとで")
        if alert.runModal() == .alertFirstButtonReturn { relaunch() }
        #else
        // (an app of iPhone / iPad cannot start itself again)
        PlatformAlert.show("Close AstroStudio and open it again to change the language.\nAstroStudio を閉じて開き直すと言語が切り替わります。")
        #endif
    }

    #if os(macOS)
    private static func relaunch() {
        let config = NSWorkspace.OpenConfiguration()
        config.createsNewApplicationInstance = true
        NSWorkspace.shared.openApplication(at: Bundle.main.bundleURL, configuration: config) { _, _ in
            DispatchQueue.main.async { NSApp.terminate(nil) }
        }
    }
    #endif
}

/// a text of the app in the language in use. %@ in the text: the values, in order (%1$@ … in another order)
func L(_ key: String, _ args: Any...) -> String {
    let text = AppLanguage.isEnglish ? (kEnglishTexts[key] ?? key) : key
    return args.isEmpty ? text : fillPlaceholders(text, args)
}

/// a text of the core (a category of the processes …) in the language in use
func coreText(_ s: String) -> String {
    s.withCString { String(cString: as_translate($0)) }
}

private func fillPlaceholders(_ t: String, _ args: [Any]) -> String {
    var out = ""
    var next = 0
    let chars = Array(t)
    var i = 0
    while i < chars.count {
        if chars[i] == "%", i + 1 < chars.count {
            if chars[i + 1] == "@" {
                if next < args.count { out += "\(args[next])" }
                next += 1
                i += 2
                continue
            }
            // %n$@
            var j = i + 1, n = 0
            while j < chars.count, let d = chars[j].wholeNumberValue { n = n * 10 + d; j += 1 }
            if j > i + 1, j + 1 < chars.count, chars[j] == "$", chars[j + 1] == "@" {
                if n >= 1 && n <= args.count { out += "\(args[n - 1])" }
                i = j + 2
                continue
            }
        }
        out.append(chars[i])
        i += 1
    }
    return out
}
