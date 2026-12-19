// iPhone / iPad: the delegates of the image viewer (ZoomableImageViewIOS.swift). In a file of their own:
// the conformance to UIKit's delegate protocols ties only these methods to the main actor, not the whole
// coordinator (it is called by the zoom bar like the Mac's).
#if os(iOS)
import UIKit

extension ViewerCoordinator: UIScrollViewDelegate {
    func viewForZooming(in scrollView: UIScrollView) -> UIView? { zoomTarget }

    func scrollViewWillBeginZooming(_ scrollView: UIScrollView, with view: UIView?) { zoomingStarted() }

    func scrollViewDidZoom(_ scrollView: UIScrollView) { zoomed() }

    func scrollViewDidScroll(_ scrollView: UIScrollView) { scrolled(dragging: scrollView.isDragging) }
}

extension ViewerCoordinator: UIGestureRecognizerDelegate {
    // the finger tracker and the taps work together with the scroll view's pan and pinch
    func gestureRecognizer(_ gestureRecognizer: UIGestureRecognizer,
                           shouldRecognizeSimultaneouslyWith other: UIGestureRecognizer) -> Bool { true }
}
#endif
