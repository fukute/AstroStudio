// A map of the observing site (SiteMapView of the macOS app): tiles of 地理院タイル in Web Mercator, the
// site's pin (red) and the other sites (gray). Click: moves the site there (picked), drag: pans, wheel / buttons:
// zoom. Where a tile is missing (outside Japan at large scales) the tile of a smaller scale is enlarged.
import QtQuick
import QtQuick.Controls
import AstroCore

Rectangle {
    id: map
    color: Theme.dark ? "#1e2a33" : "#c9dbe6"  // (the sea while tiles load)
    clip: true

    property real latitude: 35.6812   // the site (the red pin)
    property real longitude: 139.7671
    property var others: []           // [{ name, latitude, longitude }]
    signal picked(real latitude, real longitude)

    property int zoom: 9
    property real centerLat: 35.6812
    property real centerLon: 139.7671
    readonly property int tile: 256

    // ---------------------------------------------------------------- Web Mercator (world pixels at a zoom)
    function worldSize(z) { return tile * Math.pow(2, z) }
    function lonToX(lon, z) { return (lon + 180) / 360 * worldSize(z) }
    function latToY(lat, z) {
        const s = Math.sin(Math.max(-85.0511, Math.min(85.0511, lat)) * Math.PI / 180)
        return (0.5 - Math.log((1 + s) / (1 - s)) / (4 * Math.PI)) * worldSize(z)
    }
    function xToLon(x, z) { return x / worldSize(z) * 360 - 180 }
    function yToLat(y, z) {
        const n = Math.PI - 2 * Math.PI * y / worldSize(z)
        return 180 / Math.PI * Math.atan(0.5 * (Math.exp(n) - Math.exp(-n)))
    }
    function wrapLon(lon) {
        while (lon > 180) lon -= 360
        while (lon < -180) lon += 360
        return lon
    }
    readonly property real cx: lonToX(centerLon, zoom)
    readonly property real cy: latToY(centerLat, zoom)
    // the screen position of a place (the copy of the world nearest to the centre)
    function screenX(lon) {
        const w = worldSize(zoom)
        let d = lonToX(lon, zoom) - cx
        d -= Math.round(d / w) * w
        return width / 2 + d
    }
    function screenY(lat) { return height / 2 + latToY(lat, zoom) - cy }
    function latAt(y) { return yToLat(Math.max(0, Math.min(worldSize(zoom), cy + y - height / 2)), zoom) }
    function lonAt(x) { return wrapLon(xToLon(cx + x - width / 2, zoom)) }

    function setCenter(lat, lon) {
        centerLat = Math.max(-85, Math.min(85, lat))
        centerLon = wrapLon(lon)
    }
    // zooms by `step` keeping the place under (px, py) where it is
    function zoomAt(step, px, py) {
        const z = Math.max(Maps.minZoom, Math.min(Maps.maxZoom, zoom + step))
        if (z === zoom) return
        const lat = latAt(py), lon = lonAt(px)
        zoom = z
        const x = lonToX(lon, z) - (px - width / 2), y = latToY(lat, z) - (py - height / 2)
        setCenter(yToLat(Math.max(0, Math.min(worldSize(z), y)), z), xToLon(x, z))
    }
    // the pin stays in view when it is moved from outside (a search, the fields)
    function ensureVisible() {
        const x = screenX(longitude), y = screenY(latitude)
        if (x < 30 || y < 30 || x > width - 30 || y > height - 30) setCenter(latitude, longitude)
    }
    function show(lat, lon) { setCenter(lat, lon) }
    onLatitudeChanged: ensureVisible()
    onLongitudeChanged: ensureVisible()

    // ---------------------------------------------------------------- tiles
    // the tiles in view (rebuilt only when the range changes; they move with the centre)
    property var tiles: []
    property string tileRange: ""
    function updateTiles() {
        // (nothing is loaded while the map is not shown: the dialog that holds it exists from the start)
        if (!visible || width <= 0 || height <= 0) return
        const n = Math.pow(2, zoom)
        const x0 = Math.floor((cx - width / 2) / tile), x1 = Math.floor((cx + width / 2) / tile)
        const y0 = Math.max(0, Math.floor((cy - height / 2) / tile)), y1 = Math.min(n - 1, Math.floor((cy + height / 2) / tile))
        const key = [zoom, x0, x1, y0, y1, Maps.tileUrl].join("/")
        if (key === tileRange) return
        tileRange = key
        const list = []
        for (let ty = y0; ty <= y1; ++ty)
            for (let tx = x0; tx <= x1; ++tx) list.push({ z: zoom, tx: tx, ty: ty, wx: ((tx % n) + n) % n })
        tiles = list
    }
    onCxChanged: updateTiles()
    onCyChanged: updateTiles()
    onWidthChanged: updateTiles()
    onHeightChanged: updateTiles()
    onVisibleChanged: updateTiles()
    Connections { target: Maps; function onStyleChanged() { map.updateTiles() } }
    Component.onCompleted: { setCenter(latitude, longitude); updateTiles() }

    Repeater {
        model: map.tiles
        delegate: Item {
            required property var modelData
            readonly property int level: modelData.z
            // a missing tile: the one of a smaller scale, enlarged (up levels)
            property int up: 0
            x: Math.round(modelData.tx * map.tile - map.cx + map.width / 2)
            y: Math.round(modelData.ty * map.tile - map.cy + map.height / 2)
            width: map.tile
            height: map.tile
            clip: true
            visible: level === map.zoom
            Image {
                readonly property int f: Math.pow(2, parent.up)
                x: -(modelData.wx % f) * map.tile
                y: -(modelData.ty % f) * map.tile
                width: map.tile * f
                height: map.tile * f
                smooth: parent.up > 0
                asynchronous: true
                cache: true
                source: Maps.tileUrl.replace("{z}", parent.level - parent.up)
                                    .replace("{x}", Math.floor(modelData.wx / f))
                                    .replace("{y}", Math.floor(modelData.ty / f))
                onStatusChanged: {
                    if (status === Image.Error && parent.level - parent.up > Maps.minZoom && parent.up < 10) parent.up += 1
                }
            }
        }
    }

    // ---------------------------------------------------------------- pins
    Repeater {
        model: map.others
        delegate: Item {
            required property var modelData
            x: map.screenX(modelData.longitude)
            y: map.screenY(modelData.latitude)
            Rectangle {
                x: -6
                y: -6
                width: 12
                height: 12
                radius: 6
                color: "#8e8e93"
                border.color: "white"
                border.width: 2
            }
            Label {
                x: 9
                y: -8
                text: modelData.name
                font.pixelSize: 11
                color: "#202020"
                background: Rectangle { color: Qt.rgba(1, 1, 1, 0.75); radius: 3 }
                leftPadding: 3
                rightPadding: 3
            }
        }
    }
    Item {  // the site
        x: map.screenX(map.longitude)
        y: map.screenY(map.latitude)
        Rectangle {  // the point of the marker
            x: -5
            y: -14
            width: 10
            height: 10
            rotation: 45
            color: "#e5383b"
        }
        Rectangle {
            x: -13
            y: -38
            width: 26
            height: 26
            radius: 13
            color: "#e5383b"
            border.color: "white"
            border.width: 2
            Icon { anchors.centerIn: parent; name: "star"; color: "white"; implicitWidth: 13; implicitHeight: 13 }
        }
    }

    // ---------------------------------------------------------------- mouse: click picks, drag pans, wheel zooms
    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.LeftButton
        property real pressX: 0
        property real pressY: 0
        property real startCx: 0
        property real startCy: 0
        property bool dragging: false
        property real wheel: 0
        cursorShape: dragging ? Qt.ClosedHandCursor : Qt.CrossCursor
        onPressed: function(mouse) {
            pressX = mouse.x
            pressY = mouse.y
            startCx = map.cx
            startCy = map.cy
            dragging = false
        }
        onPositionChanged: function(mouse) {
            if (!pressed) return
            if (!dragging && Math.abs(mouse.x - pressX) + Math.abs(mouse.y - pressY) < 5) return
            dragging = true
            const x = startCx - (mouse.x - pressX)
            const y = Math.max(0, Math.min(map.worldSize(map.zoom), startCy - (mouse.y - pressY)))
            map.setCenter(map.yToLat(y, map.zoom), map.xToLon(x, map.zoom))
        }
        onReleased: function(mouse) {
            if (!dragging) map.picked(map.latAt(mouse.y), map.lonAt(mouse.x))
            dragging = false
        }
        onDoubleClicked: function(mouse) { map.zoomAt(1, mouse.x, mouse.y) }
        onWheel: function(event) {
            // a mouse wheel: one step a notch; a touch pad: steps as it adds up
            wheel += event.angleDelta.y
            if (Math.abs(wheel) < 120) return
            map.zoomAt(wheel > 0 ? 1 : -1, event.x, event.y)
            wheel = 0
        }
    }

    // ---------------------------------------------------------------- controls
    Column {
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.margins: 8
        spacing: 4
        Repeater {
            model: [{ icon: "plus", step: 1, tip: I18n.t("拡大") }, { icon: "minus", step: -1, tip: I18n.t("縮小") }]
            delegate: Rectangle {
                required property var modelData
                width: 28
                height: 28
                radius: 6
                color: zoomArea.pressed ? Qt.darker(Theme.panel, 1.1) : Theme.panel
                border.color: Theme.separator
                Icon { anchors.centerIn: parent; name: modelData.icon; color: Theme.text; implicitWidth: 14; implicitHeight: 14 }
                MouseArea {
                    id: zoomArea
                    anchors.fill: parent
                    hoverEnabled: true
                    onClicked: map.zoomAt(modelData.step, map.width / 2, map.height / 2)
                    ToolTip.visible: containsMouse
                    ToolTip.delay: 600
                    ToolTip.text: modelData.tip
                }
            }
        }
        Rectangle {  // back to the site
            width: 28
            height: 28
            radius: 6
            color: Theme.panel
            border.color: Theme.separator
            Icon { anchors.centerIn: parent; name: "target"; color: "#e5383b"; implicitWidth: 14; implicitHeight: 14 }
            MouseArea {
                anchors.fill: parent
                hoverEnabled: true
                onClicked: map.setCenter(map.latitude, map.longitude)
                ToolTip.visible: containsMouse
                ToolTip.delay: 600
                ToolTip.text: I18n.t("撮影場所を中央に")
            }
        }
    }
    // the kind of map
    ComboBox {
        anchors.left: parent.left
        anchors.top: parent.top
        anchors.margins: 8
        implicitWidth: 110
        font.pixelSize: 11
        model: Maps.styles
        textRole: "name"
        valueRole: "id"
        currentIndex: Math.max(0, Maps.styles.findIndex(s => s.id === Maps.style))
        onActivated: Maps.style = currentValue
    }
    // the scale: a round distance about 100 px long
    Item {
        id: scaleBar
        anchors.left: parent.left
        anchors.bottom: parent.bottom
        anchors.margins: 8
        readonly property real metersPerPixel: 40075016.686 * Math.cos(map.centerLat * Math.PI / 180) / map.worldSize(map.zoom)
        readonly property real meters: {
            const target = metersPerPixel * 100
            const p = Math.pow(10, Math.floor(Math.log(target) / Math.LN10))
            const m = target / p
            return (m >= 5 ? 5 : m >= 2 ? 2 : 1) * p
        }
        width: meters / metersPerPixel
        height: 18
        Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 3; color: "#202020"; border.color: "white" }
        Label {
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 4
            text: scaleBar.meters >= 1000 ? (scaleBar.meters / 1000) + " km" : scaleBar.meters + " m"
            font.pixelSize: 10
            color: "#202020"
            background: Rectangle { color: Qt.rgba(1, 1, 1, 0.7); radius: 2 }
            leftPadding: 2
            rightPadding: 2
        }
    }
    // the credit (地理院タイル: required, with the link to the list of tiles)
    Label {
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        text: Maps.attribution
        textFormat: Text.StyledText
        font.pixelSize: 10
        color: "#202020"
        linkColor: "#0a58ca"
        padding: 3
        background: Rectangle { color: Qt.rgba(1, 1, 1, 0.8) }
        onLinkActivated: function(link) { Qt.openUrlExternally(link) }
        HoverHandler { id: creditHover }
        ToolTip.visible: creditHover.hovered && Maps.credits !== ""
        ToolTip.delay: 500
        ToolTip.text: Maps.credits
    }
}
