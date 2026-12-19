// iPhone / iPad: "ファイルに保存" — the system's picker that copies a file the app saved in its folder to a place
// the user chooses (iCloud Drive, the device, another app). (The app's folder is also in the Files app.)
#include <QString>

#import <UIKit/UIKit.h>

namespace {

UIViewController* astroTopViewController() {
    UIWindow* window = nil;
    for (UIScene* scene in UIApplication.sharedApplication.connectedScenes) {
        if (![scene isKindOfClass:[UIWindowScene class]]) continue;
        for (UIWindow* w in ((UIWindowScene*)scene).windows)
            if (w.isKeyWindow) {
                window = w;
                break;
            }
        if (window) break;
    }
    if (!window)
        for (UIScene* scene in UIApplication.sharedApplication.connectedScenes)
            if ([scene isKindOfClass:[UIWindowScene class]] && ((UIWindowScene*)scene).windows.count > 0) {
                window = ((UIWindowScene*)scene).windows.firstObject;
                break;
            }
    UIViewController* top = window.rootViewController;
    while (top.presentedViewController) top = top.presentedViewController;
    return top;
}

}  // namespace

void astroOfferExport(const QString& path) {
    NSString* file = path.toNSString();
    dispatch_async(dispatch_get_main_queue(), ^{
        UIViewController* top = astroTopViewController();
        if (!top) return;
        NSURL* url = [NSURL fileURLWithPath:file];
        UIDocumentPickerViewController* picker =
            [[UIDocumentPickerViewController alloc] initForExportingURLs:@[url] asCopy:YES];
        picker.modalPresentationStyle = UIModalPresentationFormSheet;
        [top presentViewController:picker animated:YES completion:nil];
#if !__has_feature(objc_arc)
        [picker release];
#endif
    });
}
