import QtQuick 2.15
import SceneGraphRendering 1.0
import QtCore
import scene2d
import kqml_types 1.0
import "UsblNodeLogic.js" as UsblNode

Item {
    id: workspace

    required property var store

    // The USBL plan, for the map layer only. The 3D scene draws the plan's beacons, and this is
    // the only route from the plan (owned in MainWindow, for the session) to the scene object.
    property var usblPlan: null

    property alias inputState: inputStateObject
    property bool sizeReportPending: false
    property var paneHostStacksByLeafId: ({})
    property var plotItemsByLeafId: ({})
    readonly property var loupeSourcePlot: globalPopupPlot
    property Item active3DHostItem: null
    property int active3DLeafId: -1
    onActive3DLeafIdChanged: if (store) store.active3DLeafId = active3DLeafId
    property var active3DPane: null   // current Pane3DWindow, for ESC routing
    readonly property alias scene3dViewItem: scene3dView

    property var primaryPlotItem: null
    property var secondaryPlotItem: null
    readonly property int secondaryEchogramKey: workspace.store ? workspace.store.secondaryEchogramKey : 10000
    readonly property var leafRects: workspace.store ? workspace.store.leafRects : []

    readonly property var visibleEchograms: {
        var out = []
        var map = workspace.plotItemsByLeafId
        var st = workspace.store
        if (!map || !st) return out
        for (var key in map) {
            if (!Object.prototype.hasOwnProperty.call(map, key)) continue
            var plot = map[key]
            if (!plot || plot.visible === false) continue
            var leafId = parseInt(key)
            var label = (leafId === st.globalPopupLeafId)
                        ? qsTr("Global pop-up")
                        : qsTr("Echogram") + " " + plot.indx
            out.push({ key: leafId, label: label, plot: plot })
        }
        out.sort(function(a, b) { return (a.plot.indx || 0) - (b.plot.indx || 0) })
        if (workspace.secondaryPlotItem && st.effectiveSecondaryMode === "2D")
            out.push({ key: workspace.secondaryEchogramKey,
                       label: qsTr("Second window"),
                       plot: workspace.secondaryPlotItem })
        return out
    }
    readonly property string inputDeviceLabel: inputStateObject.displayLabel
    readonly property color inputDeviceColor: inputStateObject.displayColor

    function reportWorkspaceSize() {
        if (!workspace.store || typeof workspace.store.setWorkspaceSize !== "function")
            return
        workspace.store.setWorkspaceSize(width, height)
    }

    function scheduleWorkspaceSizeReport() {
        if (sizeReportPending)
            return

        sizeReportPending = true
        Qt.callLater(function() {
            sizeReportPending = false
            reportWorkspaceSize()
        })
    }

    function forwardScene3DMousePress(mouseButtons, x, y, keyboardKey) {
        if (scene3dView && typeof scene3dView.mousePressTrigger === "function")
            scene3dView.mousePressTrigger(mouseButtons, x, y, keyboardKey)
    }

    function forwardScene3DMouseMove(mouseButtons, x, y, keyboardKey) {
        if (scene3dView && typeof scene3dView.mouseMoveTrigger === "function")
            scene3dView.mouseMoveTrigger(mouseButtons, x, y, keyboardKey)
    }

    function forwardScene3DMouseRelease(mouseButtons, x, y, keyboardKey) {
        if (scene3dView && typeof scene3dView.mouseReleaseTrigger === "function")
            scene3dView.mouseReleaseTrigger(mouseButtons, x, y, keyboardKey)
    }

    function forwardScene3DMouseWheel(mouseButtons, x, y, angleDelta, keyboardKey) {
        if (scene3dView && typeof scene3dView.mouseWheelTrigger === "function")
            scene3dView.mouseWheelTrigger(mouseButtons, x, y, angleDelta, keyboardKey)
    }

    function forwardScene3DKeyPress(key) {
        if (scene3dView && typeof scene3dView.keyPressTrigger === "function")
            return scene3dView.keyPressTrigger(key)
        return false
    }

    function forwardScene3DPinch(prevCenter, currCenter, scaleDelta, angleDelta) {
        if (scene3dView && typeof scene3dView.pinchTrigger === "function")
            scene3dView.pinchTrigger(prevCenter, currCenter, scaleDelta, angleDelta)
    }

    function cancelScene3DPointerInteraction() {
        if (scene3dView && typeof scene3dView.cancelPointerInteraction === "function")
            scene3dView.cancelPointerInteraction()
    }

    function toggleGlobalPopupFullscreen() {
        if (workspace.store)
            workspace.store.globalPopupFullscreen = !workspace.store.globalPopupFullscreen
    }

    InputDeviceState {
        id: inputStateObject
    }

    function normalizedPaneMode(value) {
        return value === "3D" ? "3D" : value === "Video" ? "Video" : "2D"
    }

    function copyArray(values) {
        return values.slice(0)
    }

    function plotItemForLeaf(leafId) {
        if (leafId === undefined || leafId === null || leafId < 0)
            return null

        var item = plotItemsByLeafId[String(leafId)]
        return item !== undefined && item !== null ? item : null
    }

    function forEachRegisteredPlotItem(callback) {
        if (typeof callback !== "function")
            return

        for (var key in plotItemsByLeafId) {
            if (!Object.prototype.hasOwnProperty.call(plotItemsByLeafId, key))
                continue

            var item = plotItemsByLeafId[key]
            if (!item || item.visible === false || item.enabled === false)
                continue

            callback(item, key)
        }
    }

    function applyLegacy2DHotkey(functionName, parameter) {
        var fn = typeof functionName === "string" ? functionName : ""
        if (fn === "")
            return false

        var delta = Number(parameter)
        if (!isFinite(delta) || delta === 0)
            delta = 5

        var handled = false
        function applyToVisiblePlots(action) {
            forEachRegisteredPlotItem(function(item) {
                handled = true
                action(item)
            })
            var sec = workspace.secondaryPlotItem
            if (sec && workspace.store && workspace.store.effectiveSecondaryMode === "2D") {
                handled = true
                action(sec)
            }
        }

        switch (fn) {
        case "horScrollLeft":
            applyToVisiblePlots(function(item) { item.horScrollEvent(-delta) })
            break
        case "horScrollRight":
            applyToVisiblePlots(function(item) { item.horScrollEvent(delta) })
            break
        case "verScrollUp":
            applyToVisiblePlots(function(item) { item.verScrollEvent(-delta) })
            break
        case "verScrollDown":
            applyToVisiblePlots(function(item) { item.verScrollEvent(delta) })
            break
        case "verZoomOut":
            applyToVisiblePlots(function(item) { item.verZoomEvent(-delta) })
            break
        case "verZoomIn":
            applyToVisiblePlots(function(item) { item.verZoomEvent(delta) })
            break
        case "increaseLowLevel":
            applyToVisiblePlots(function(item) {
                var newLow = Math.min(120, item.getLowEchogramLevel() + delta)
                var newHigh = item.getHighEchogramLevel()
                if (newLow > newHigh)
                    newHigh = newLow
                item.plotEchogramSetLevels(newLow, newHigh)
                item.setLevels(newLow, newHigh)
            })
            break
        case "decreaseLowLevel":
            applyToVisiblePlots(function(item) {
                var low = Math.max(0, item.getLowEchogramLevel() - delta)
                var high = item.getHighEchogramLevel()
                item.plotEchogramSetLevels(low, high)
                item.setLevels(low, high)
            })
            break
        case "increaseHighLevel":
            applyToVisiblePlots(function(item) {
                var high = Math.min(120, item.getHighEchogramLevel() + delta)
                var low = item.getLowEchogramLevel()
                item.plotEchogramSetLevels(low, high)
                item.setLevels(low, high)
            })
            break
        case "decreaseHighLevel":
            applyToVisiblePlots(function(item) {
                var high = Math.max(0, item.getHighEchogramLevel() - delta)
                var low = item.getLowEchogramLevel()
                if (high < low)
                    low = high
                item.plotEchogramSetLevels(low, high)
                item.setLevels(low, high)
            })
            break
        case "prevTheme":
            applyToVisiblePlots(function(item) { item.stepEchogramTheme(-1) })
            break
        case "nextTheme":
            applyToVisiblePlots(function(item) { item.stepEchogramTheme(1) })
            break
        case "toggleEchogramType":
            applyToVisiblePlots(function(item) { item.toggleEchogramType() })
            break
        default:
            return false
        }

        return handled
    }

    function apply3DHotkey(functionName, parameter) {
        var fn = typeof functionName === "string" ? functionName : ""
        if (fn === "")
            return false
        if (active3DHostItem === null || !scene3dView)
            return false

        var step = Number(parameter)
        if (!isFinite(step) || step <= 0)
            step = 1

        switch (fn) {
        case "scene3dZoomIn":
            scene3dView.zoomStepTrigger(step)
            return true
        case "scene3dZoomOut":
            scene3dView.zoomStepTrigger(-step)
            return true
        case "resetDepthZoom3D":
            scene3dView.resetVerticalScale()
            return true
        case "resetCameraTop3D":
            scene3dView.resetCameraAngleTrigger()
            return true
        case "cameraShiftXMinus3D":
            scene3dView.panStepTrigger(0, -step)
            return true
        case "cameraShiftXPlus3D":
            scene3dView.panStepTrigger(0, step)
            return true
        case "cameraShiftYMinus3D":
            scene3dView.panStepTrigger(-step, 0)
            return true
        case "cameraShiftYPlus3D":
            scene3dView.panStepTrigger(step, 0)
            return true
        case "cameraShiftZMinus3D":
            scene3dView.zStepTrigger(-step)
            return true
        case "cameraShiftZPlus3D":
            scene3dView.zStepTrigger(step)
            return true
        case "toggleBoatTrack3D":
            if (workspace.store)
                workspace.store.boatTrackVisible = !workspace.store.boatTrackVisible
            return true
        case "toggleBottomTrack3D":
            if (workspace.store)
                workspace.store.bottomTrackVisible = !workspace.store.bottomTrackVisible
            return true
        case "toggleIsobaths3D":
            if (workspace.store)
                workspace.store.isobathsVisible = !workspace.store.isobathsVisible
            return true
        case "toggleMosaic3D":
            if (workspace.store)
                workspace.store.mosaicVisible = !workspace.store.mosaicVisible
            return true
        default:
            return false
        }
    }

    function leafRectForId(leafId) {
        if (!leafRects)
            return null

        for (var i = 0; i < leafRects.length; ++i) {
            if (leafRects[i].leafId === leafId)
                return leafRects[i]
        }

        return null
    }

    function firstVisiblePlotItem() {
        if (workspace.store && workspace.store.leafRects) {
            for (var i = 0; i < workspace.store.leafRects.length; ++i) {
                var rect = workspace.store.leafRects[i]
                if (!rect)
                    continue

                var item = plotItemForLeaf(rect.leafId)
                if (item)
                    return item
            }
        }

        for (var key in plotItemsByLeafId) {
            if (Object.prototype.hasOwnProperty.call(plotItemsByLeafId, key) && plotItemsByLeafId[key])
                return plotItemsByLeafId[key]
        }

        return null
    }

    function paneHostItemForLeaf(leafId, mode) {
        if (leafId === undefined || leafId === null || leafId < 0)
            return null

        var stack = paneHostStacksByLeafId[String(leafId)]
        if (!stack || stack.length === 0)
            return null

        var targetMode = normalizedPaneMode(mode)
        for (var i = stack.length - 1; i >= 0; --i) {
            var entry = stack[i]
            if (!entry)
                continue
            if (targetMode !== "" && normalizedPaneMode(entry.mode) !== targetMode)
                continue
            return entry.hostItem
        }

        return null
    }

    function copyObject(values) {
        var next = {}
        if (!values)
            return next

        for (var key in values) {
            if (Object.prototype.hasOwnProperty.call(values, key))
                next[key] = values[key]
        }
        return next
    }

    function registerPlotItem(leafId, item) {
        if (leafId < 0 || !item)
            return

        var key = String(leafId)
        if (plotItemsByLeafId[key] === item)
            return

        var nextItems = copyObject(plotItemsByLeafId)
        nextItems[key] = item
        plotItemsByLeafId = nextItems
        refreshPrimaryPlotItem()
        applyEchogramLoupeToPlot(item)
    }

    function applyEchogramLoupeToPlot(item) {
        if (!item || !item.viewState || !workspace.store)
            return
        item.viewState.loupeSize = workspace.store.echogramLoupeSize
        item.viewState.loupeZoom = workspace.store.echogramLoupeZoom
        item.viewState.loupeVisible = workspace.store.echogramLoupeVisible
    }

    function applyEchogramLoupeToAll() {
        for (var key in plotItemsByLeafId) {
            if (Object.prototype.hasOwnProperty.call(plotItemsByLeafId, key))
                applyEchogramLoupeToPlot(plotItemsByLeafId[key])
        }
    }

    function echogramLoupePreviewAll(phase) {
        for (var key in plotItemsByLeafId) {
            if (!Object.prototype.hasOwnProperty.call(plotItemsByLeafId, key))
                continue
            var p = plotItemsByLeafId[key]
            if (!p)
                continue
            if (phase === "begin" && p.beginLoupeZoomPreview)
                p.beginLoupeZoomPreview()
            else if (phase === "update" && p.updateLoupeZoomPreview)
                p.updateLoupeZoomPreview()
            else if (phase === "end" && p.endLoupeZoomPreview)
                p.endLoupeZoomPreview()
        }
    }

    Connections {
        target: workspace.store
        function onEchogramLoupeApplyRequested() { workspace.applyEchogramLoupeToAll() }
        function onEchogramLoupePreviewPhase(phase) { workspace.echogramLoupePreviewAll(phase) }
    }

    function unregisterPlotItem(leafId, item) {
        if (leafId < 0 || !item)
            return

        var key = String(leafId)
        if (plotItemsByLeafId[key] !== item)
            return

        var nextItems = copyObject(plotItemsByLeafId)
        delete nextItems[key]
        plotItemsByLeafId = nextItems
        refreshPrimaryPlotItem()
    }

    function refreshPrimaryPlotItem() {
        var activeLeafPlot = workspace.store ? plotItemForLeaf(workspace.store.activeLeafId) : null
        if (activeLeafPlot) {
            primaryPlotItem = activeLeafPlot
            return
        }

        var visiblePlot = firstVisiblePlotItem()
        if (visiblePlot) {
            primaryPlotItem = visiblePlot
            return
        }

        for (var key in plotItemsByLeafId) {
            if (Object.prototype.hasOwnProperty.call(plotItemsByLeafId, key) && plotItemsByLeafId[key]) {
                primaryPlotItem = plotItemsByLeafId[key]
                return
            }
        }
        primaryPlotItem = null
    }

    function refreshHostAssignmentsForLeaf(leafId) {
        var stack = paneHostStacksByLeafId[leafId]
        var topEntry = stack && stack.length > 0 ? stack[stack.length - 1] : null

        if (!topEntry) {
            if (active3DLeafId === leafId) {
                active3DLeafId = -1
                active3DHostItem = null
            }
            return
        }

        var mode = normalizedPaneMode(topEntry.mode)

        if (mode === "3D") {
            active3DLeafId = leafId
            active3DHostItem = topEntry.hostItem
        } else if (active3DLeafId === leafId) {
            active3DLeafId = -1
            if (active3DHostItem === topEntry.hostItem)
                active3DHostItem = null
        }
    }

    function registerPaneHost(leafId, hostItem, mode) {
        if (leafId < 0 || !hostItem)
            return

        var normalizedMode = normalizedPaneMode(mode)
        var stack = paneHostStacksByLeafId[leafId]
        var nextStack = []
        if (stack && stack.length > 0) {
            for (var i = 0; i < stack.length; ++i) {
                if (stack[i].hostItem !== hostItem)
                    nextStack.push(stack[i])
            }
        }

        nextStack.push({ hostItem: hostItem, mode: normalizedMode })
        var nextStacks = copyObject(paneHostStacksByLeafId)
        nextStacks[String(leafId)] = nextStack
        paneHostStacksByLeafId = nextStacks
        refreshHostAssignmentsForLeaf(leafId)
    }

    function unregisterPaneHost(leafId, hostItem) {
        var stack = paneHostStacksByLeafId[leafId]
        if (!stack || stack.length === 0)
            return

        var nextStack = []
        var removed = false
        for (var i = 0; i < stack.length; ++i) {
            if (stack[i].hostItem === hostItem) {
                removed = true
                continue
            }
            nextStack.push(stack[i])
        }

        if (!removed)
            return

        var nextStacks = copyObject(paneHostStacksByLeafId)
        nextStacks[String(leafId)] = nextStack
        paneHostStacksByLeafId = nextStacks
        refreshHostAssignmentsForLeaf(leafId)
    }

    onWidthChanged: scheduleWorkspaceSizeReport()
    onHeightChanged: scheduleWorkspaceSizeReport()

    Component.onCompleted: {
        scheduleWorkspaceSizeReport()
    }

    Connections {
        target: workspace.store
        ignoreUnknownSignals: true

        function onActiveLeafIdChanged() {
            refreshPrimaryPlotItem()
        }
    }

    Item {
        id: renderRoot
        anchors.fill: parent
        z: -10

        Connections {
            target: typeof videoStreams !== "undefined" ? videoStreams : null
            ignoreUnknownSignals: true

            function onStreamsChanged() {
                if (workspace.store)
                    workspace.store.autoAssignVideoSources()
            }
        }

        Connections {
            target: workspace.store
            ignoreUnknownSignals: true

            function onLeafRectsChanged() {
                workspace.store.autoAssignVideoSources()
            }
        }

        GraphicsScene3dView {
            id: scene3dView
            objectName: "GraphicsScene3dView"
            parent: workspace.active3DHostItem ? workspace.active3DHostItem : renderRoot
            anchors.fill: parent
            visible: workspace.active3DHostItem !== null
            focus: true

            function _applyLoupeGate() {
                if (workspace.store)
                    setSyncLoupeUiAllowed(workspace.store.threeDLoupeAllowed)
            }

            Connections {
                target: workspace.store
                function onThreeDLoupeAllowedChanged() { scene3dView._applyLoupeGate() }
            }

            // ── which beacons the map draws ───────────────────────────────────
            // The plan's nodes, with the identity colour from the one address table, handed to
            // the C++ layer. It accumulates a track for every address that answers but presents
            // only what this names, so adding a node reveals a history that was already there.
            //
            // GUARDED BY THE LAST PUSHED VALUE, not by the binding. UsblPlanStore commits a deep
            // clone on every edit, so `nodes` is a new array even when a change touched only the
            // command groups -- and the receiving end re-projects every remembered fix of every
            // beacon. A string compare here is cheaper than that by any measure.
            property string _usblPushed: ""

            function _pushUsblNodes() {
                if (!usblLayer)
                    return
                var spec = UsblNode.mapSpec(workspace.usblPlan ? workspace.usblPlan.nodes : [])
                var out = []
                for (var i = 0; i < spec.length; ++i) {
                    out.push({ "addr":   spec[i].addr,
                               "active": spec[i].active,
                               "color":  String(DataFieldCatalog.usblAddressColor(spec[i].addr)) })
                }
                var stamp = JSON.stringify(out)
                if (stamp === _usblPushed)
                    return
                _usblPushed = stamp
                usblLayer.setNodes(out)
            }

            Connections {
                target: workspace.usblPlan
                function onNodesChanged() { scene3dView._pushUsblNodes() }
            }

            Rectangle {
                anchors.top: parent.top
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.topMargin: 8
                width: Math.min(parent.width - 24, 460)
                height: staleNavigationLabel.implicitHeight + 16
                visible: dataset.liveNavigationStale
                color: "#dd302b20"
                radius: 6
                z: 11
                Text {
                    id: staleNavigationLabel
                    anchors.fill: parent
                    anchors.margins: 8
                    text: dataset.liveNavigationStatus
                    color: "#ffe6a0"
                    wrapMode: Text.WordWrap
                    horizontalAlignment: Text.AlignHCenter
                }
            }

            // This canvas is independent of the frequently repainted waypoint layer.
            // Plot only measured cells. Empty water between tracks stays transparent.
            Canvas {
                id: echoOverlay
                objectName: "carpEchoOverlay"
                anchors.fill: parent
                z: 9
                readonly property var advisor: typeof carpSpot === "undefined" ? null : carpSpot
                readonly property int layerIndex: advisor ? (advisor.echoLayer || 0) : 0
                readonly property var scaleInfo: [
                    null,
                    [qsTr("Глубина"), qsTr("Мельче"), qsTr("Глубже"),
                     ["#fef4bd","#a3e6ce","#4bd9cc","#27a9d8","#3e82eb","#5856cc","#51258d"]],
                    [qsTr("Сила эха"), qsTr("Слабее"), qsTr("Сильнее"),
                     ["#4a3584","#6566b6","#9b85c2","#d7aec4","#ffc690","#ff8944","#ee4638"]],
                    [qsTr("Рассеяние"), qsTr("Слабее"), qsTr("Сильнее"),
                     ["#2f6888","#5899ab","#8ecac3","#efe7b2","#f1b878","#ea784e","#b33852"]],
                    [qsTr("Покрытие травой"), "0%", "100%",
                     ["#f7e3bd","#d4e698","#a1db71","#63ca70","#28a76a","#0b7e65","#044d49"]],
                    [qsTr("Грунт по эталонам"), qsTr("Твёрже"), qsTr("Мягче"),
                     ["#503652","#80516b","#b07072","#dc966d","#f0b976","#ffda8f","#fff4c9"]]
                ][layerIndex]
                readonly property var cells: {
                    if (!scaleInfo) return []
                    const result = []
                    const colors = scaleInfo[3]
                    for (const p of (advisor.echoCells || [])) {
                        if (!p || !Number.isFinite(p.lat) || !Number.isFinite(p.lon)
                            || !Number.isFinite(p.value) || p.value < 0 || p.value > 1) continue
                        result.push({lat: p.lat, lon: p.lon, tint: colors[Math.round(p.value * (colors.length - 1))]})
                    }
                    return result
                }
                visible: cells.length > 0
                onCellsChanged: requestPaint()
                onVisibleChanged: if (visible) requestPaint()
                onWidthChanged: requestPaint()
                onHeightChanged: requestPaint()
                // There is no common camera signal across all map/3D modes.
                // Check a few projected positions rather than paint 8,000 cells at rest.
                Timer {
                    property string previous: ""
                    running: echoOverlay.visible
                    repeat: true
                    interval: 100
                    onTriggered: {
                        const points = echoOverlay.cells
                        const n = Math.min(points.length, 7)
                        let stamp = ""
                        for (let i = 0; i < n; ++i) {
                            const p = points[Math.round(i * (points.length - 1) / Math.max(1, n - 1))]
                            const pos = scene3dView.projectAutopilotWaypoint(p.lat, p.lon)
                            stamp += pos.visible + "/" + Math.round(pos.x) + "/" + Math.round(pos.y) + ";"
                        }
                        if (stamp !== previous) {
                            previous = stamp
                            echoOverlay.requestPaint()
                        }
                    }
                }
                onPaint: {
                    const ctx = getContext("2d")
                    ctx.clearRect(0, 0, width, height)
                    for (const p of cells) {
                        const pos = scene3dView.projectAutopilotWaypoint(p.lat, p.lon)
                        if (!pos.visible) continue
                        const x = Math.round(pos.x), y = Math.round(pos.y)
                        ctx.fillStyle = "rgba(16, 29, 42, 0.60)"
                        ctx.fillRect(x - 3, y - 3, 7, 7)
                        ctx.fillStyle = p.tint
                        ctx.fillRect(x - 2, y - 2, 5, 5)
                    }
                }
            }

            Rectangle {
                id: echoLegend
                objectName: "carpEchoLegend"
                parent: workspace.active3DHostItem ? workspace.active3DHostItem.parent : scene3dView
                z: 0.6
                anchors.left: parent.left
                anchors.leftMargin: 10
                anchors.bottom: parent.bottom
                anchors.bottomMargin: 18 + AppPalette.splitHitSizePx / 2 + Math.round(40 * AppPalette.scale)
                width: 212
                height: 66
                radius: 9
                color: "#ee142334"
                border.color: "#505f70"
                visible: echoOverlay.visible && !autopilotPointOverlay.detail
                         && parent.width >= width + 76 && parent.height >= height + anchors.bottomMargin + 60
                readonly property var info: echoOverlay.scaleInfo || ["", "", "", []]
                Column {
                    x: 11
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 4
                    width: 147
                    Text {
                        color: "#ffffff"
                        font.pixelSize: 13
                        font.bold: true
                        text: echoLegend.info[0]
                    }
                    Row {
                        Repeater {
                            model: echoLegend.info[3]
                            Rectangle { required property string modelData; width: 21; height: 8; color: modelData }
                        }
                    }
                    Item {
                        width: parent.width
                        height: Math.max(lowLabel.implicitHeight, highLabel.implicitHeight)
                        Text { id: lowLabel; font.pixelSize: 12; color: "#e1ecf5"; text: echoLegend.info[1] }
                        Text { id: highLabel; anchors.right: parent.right; font.pixelSize: 12; color: "#e1ecf5"; text: echoLegend.info[2] }
                    }
                }
                KButton {
                    objectName: "closeCarpEchoLayer"
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.right: parent.right
                    anchors.rightMargin: 5
                    width: 44
                    height: 44
                    horizontalPadding: 0
                    normalBg: "transparent"
                    normalBorder: "transparent"
                    hoverBg: "#35485e"
                    textColor: "#ffffff"
                    fontPixelSize: 22
                    text: "×"
                    toolTipText: qsTr("Скрыть слой промера")
                    Accessible.name: toolTipText
                    enabled: !workspace.store || (!workspace.store.editableMode && !workspace.store.inputLocked
                                                 && workspace.store.modePickerLeafId === -1)
                    onClicked: echoOverlay.advisor.echoLayer = 0
                }
            }

            // Read-only live points from the lake chosen by STM32. Uses the same
            // camera/projection as the existing map; no separate map or editable contacts.
            Canvas {
                id: autopilotPointOverlay
                objectName: "autopilotPointOverlay"
                // Keep archived places read-only. Slot numbers are only labels.
                readonly property int historyLake: fishingSync.currentLake >= 0
                    ? fishingSync.currentLake : (fishingJournal.session.id ? fishingJournal.session.lake : -1)
                readonly property var history: {
                    if (!fishingSync.historyVisible) return []
                    const lake = historyLake
                    return fishingJournal.places.filter(p => (lake < 0 || p.lake === lake)
                        && (p.deployments || p.currentSlot))
                }
                property var targets: []
                property int selectedId: 0
                readonly property var detail: selectedId ? history.find(p => p.id === selectedId) : null
                onHistoryChanged: {
                    targets = []
                    if (selectedId && !history.some(p => p.id === selectedId)) selectedId = 0
                    requestPaint()
                }
                function historyColor(place) {
                    const hours = place.confirmedHours
                    if (hours < 4) return "#a8b4c3"
                    if (!place.bites && hours >= 8) return "#ff665a"
                    return place.bites * 4 >= hours ? "#3bd18d" : "#ffd257"
                }
                function drawHistory(ctx) {
                    const hits = []
                    const occupied = {}
                    for (const p of history) {
                        const pos = scene3dView.projectAutopilotWaypoint(p.lat, p.lon)
                        if (!pos.visible) continue
                        hits.push({x: pos.x, y: pos.y, id: p.id})
                        const tint = historyColor(p)
                        const live = p.currentSlot && p.lake === fishingSync.currentLake
                        ctx.beginPath()
                        ctx.arc(pos.x, pos.y, live ? 14 : 8, 0, 2 * Math.PI)
                        ctx.fillStyle = live ? "#60212934" : tint
                        ctx.fill()
                        ctx.lineWidth = 3
                        ctx.strokeStyle = p.id === selectedId ? "white" : (live ? tint : "#242b38")
                        ctx.stroke()
                        const col = Math.round(pos.x / 96), row = Math.round(pos.y / 20)
                        const cell = col + "/" + row
                        if (occupied[cell]) continue
                        occupied[cell] = true
                        const label = (p.maxKg >= 10 ? "★ " : "") + "М" + p.id + " · "
                                      + p.bites + "/" + Number(p.confirmedHours).toFixed(1) + "ч"
                        ctx.font = "bold 12px sans-serif"
                        ctx.textAlign = "center"
                        ctx.textBaseline = "top"
                        ctx.lineWidth = 3
                        ctx.strokeStyle = "#18222c"
                        ctx.strokeText(label, pos.x, pos.y + 17)
                        ctx.fillStyle = tint
                        ctx.fillText(label, pos.x, pos.y + 17)
                    }
                    targets = hits
                }
                // Model outputs are local overlays only. Never publish them as boat waypoints.
                readonly property var recommendations: (echoOverlay.advisor && echoOverlay.advisor.markers) || []
                onRecommendationsChanged: requestPaint()
                Connections {
                    target: echoOverlay.advisor
                    ignoreUnknownSignals: true
                    function onFocusRequested(lat, lon, radius) {
                        if (!scene3dView.visible) return
                        const delta = Math.max(12, 2.2 * radius) / 111195
                        scene3dView.fitAutopilotWaypoints([
                            {latitude: lat - delta, longitude: lon},
                            {latitude: lat + delta, longitude: lon}
                        ])
                        autopilotPointOverlay.requestPaint()
                    }
                }
                function drawRecommendations(ctx) {
                    const used = []
                    const marks = recommendations.slice().sort((a,b) => Number(b.selected) - Number(a.selected))
                    for (const p of marks) {
                        const pos = scene3dView.projectAutopilotWaypoint(p.lat,p.lon)
                        if (!pos.visible) continue
                        const tint = !p.rank ? "#ffbc6b" : p.selected ? "#fff397" : "#6affed"
                        const delta = p.radius / 111195
                        const lonDelta = delta / Math.cos(p.lat * Math.PI / 180)
                        // Project the whole footprint so an oblique camera gives an ellipse.
                        ctx.beginPath()
                        let visibleRing = true
                        for (let i=0; i<20; ++i) {
                            const a = i * Math.PI / 10
                            const v = scene3dView.projectAutopilotWaypoint(p.lat+delta*Math.sin(a),
                                                                           p.lon+lonDelta*Math.cos(a))
                            if (!v.visible) { visibleRing = false; break }
                            if (!i) ctx.moveTo(v.x,v.y)
                            else ctx.lineTo(v.x,v.y)
                        }
                        if (visibleRing) {
                            ctx.closePath()
                            ctx.fillStyle = p.rank ? "rgba(57,213,191,0.16)" : "rgba(255,172,78,0.16)"
                            ctx.fill()
                            ctx.lineWidth = p.selected ? 3 : 1.5
                            ctx.strokeStyle = tint
                            ctx.stroke()
                        }
                        ctx.beginPath()
                        ctx.arc(pos.x,pos.y,p.selected?19:16,0,2*Math.PI)
                        ctx.lineWidth = p.selected?3:2
                        ctx.strokeStyle = tint
                        ctx.stroke()
                        const label = (p.rank ? "AI " + p.rank : "AI ?") + " · " + Math.round(p.finalScore)
                        const left = Math.max(2,Math.min(width-88,pos.x+(pos.x > width-112 ? -105:20)))
                        let top = Math.max(2,Math.min(height-26,pos.y-29))
                        for (let k=0; k<5 && used.some(b => Math.abs(b.x-left)<88 && Math.abs(b.y-top)<25); ++k)
                            top = (top+27 < height-25 ? top+27 : Math.max(2,pos.y-58))
                        used.push({x:left,y:top})
                        ctx.beginPath()
                        ctx.moveTo(pos.x+(left<pos.x?-15:15),pos.y-6)
                        ctx.lineTo(left+43,top+12)
                        ctx.lineWidth = 1.5
                        ctx.strokeStyle = tint
                        ctx.stroke()
                        ctx.fillStyle = "#132932"
                        ctx.fillRect(left,top,86,24)
                        ctx.lineWidth = 1
                        ctx.strokeRect(left,top,86,24)
                        ctx.fillStyle = tint
                        ctx.textAlign = "center"
                        ctx.textBaseline = "middle"
                        ctx.font = "bold 13px sans-serif"
                        ctx.fillText(label,left+43,top+12)
                    }
                }
                function pointAt(x, y) {
                    let closest = 22 * 22, id = 0
                    for (const hit of targets) {
                        const dx = x - hit.x, dy = y - hit.y
                        const d = dx * dx + dy * dy
                        if (d < closest) {
                            id = hit.id
                            closest = d
                        }
                    }
                    return id
                }
                // The input bridge is a sibling above the rendered scene. Intercept
                // only marker presses below the toolbars, keeping map gestures intact.
                Item {
                    parent: workspace.active3DHostItem ? workspace.active3DHostItem.parent : scene3dView
                    anchors.fill: parent
                    z: 0.5
                    clip: true
                    visible: autopilotPointOverlay.visible && autopilotPointOverlay.history.length > 0
                    enabled: !workspace.store || (!workspace.store.editableMode && !workspace.store.inputLocked
                                                   && workspace.store.modePickerLeafId === -1)
                    MouseArea {
                        anchors.fill: parent
                        property int marker: 0
                        onPressed: function(mouse) {
                            marker = autopilotPointOverlay.pointAt(mouse.x, mouse.y)
                            mouse.accepted = marker > 0
                            if (!marker) autopilotPointOverlay.selectedId = 0
                        }
                        onReleased: function(mouse) {
                            if (marker && marker === autopilotPointOverlay.pointAt(mouse.x, mouse.y))
                                autopilotPointOverlay.selectedId = marker
                        }
                    }
                    Rectangle {
                        id: historyCard
                        readonly property var place: autopilotPointOverlay.detail
                        visible: !!place
                        anchors.horizontalCenter: parent.horizontalCenter
                        anchors.bottom: parent.bottom
                        anchors.bottomMargin: 12
                        radius: 8
                        color: "#ed18222c"
                        width: Math.min(360, Math.max(0, parent.width - 16))
                        height: detailText.implicitHeight + 20
                        border.color: place ? autopilotPointOverlay.historyColor(place) : "transparent"
                        Text {
                            id: detailText
                            anchors.fill: parent
                            anchors.margins: 10
                            anchors.rightMargin: 42
                            textFormat: Text.PlainText
                            wrapMode: Text.Wrap
                            font.pixelSize: 14
                            color: "white"
                            text: {
                                const p = historyCard.place
                                if (!p) return ""
                                return p.name + qsTr(" · озеро %1").arg(p.lake)
                                     + (p.currentSlot ? (p.lake === fishingSync.currentLake
                                        ? qsTr(" · №%1") : qsTr(" · в памяти №%1")).arg(p.currentSlot) : qsTr(" · архив"))
                                     + qsTr("\n%1 покл. за %2 уд.-ч · карпов %3").arg(p.bites)
                                         .arg(Number(p.confirmedHours).toFixed(1)).arg(p.carp)
                                     + (p.maxKg ? qsTr(" · макс. %1 кг").arg(Number(p.maxKg).toFixed(2)) : "")
                                     + (p.later ? qsTr("\nБез итога %1").arg(p.later) : "")
                            }
                        }
                        Text {
                            anchors.right: parent.right
                            anchors.rightMargin: 12
                            anchors.verticalCenter: parent.verticalCenter
                            text: "×"
                            font.pixelSize: 23
                            color: "white"
                        }
                        MouseArea {
                            anchors.fill: parent
                            onClicked: autopilotPointOverlay.selectedId = 0
                        }
                    }
                }
                anchors.fill: parent
                z: 10
                onWidthChanged: requestPaint()
                onHeightChanged: requestPaint()
                onPaint: {
                    var ctx = getContext("2d")
                    ctx.clearRect(0, 0, width, height)
                    if (history.length) drawHistory(ctx)
                    var points = autopilotBridge.waypoints
                    for (var i = 0; i < points.length; ++i) {
                        var point = points[i]
                        var pos = scene3dView.projectAutopilotWaypoint(point.latitude, point.longitude)
                        if (!pos.visible) continue
                        ctx.beginPath()
                        ctx.arc(pos.x, pos.y, 9, 0, 2 * Math.PI)
                        ctx.fillStyle = point.number === 0 ? "#16754b" : "#b35000"
                        ctx.fill()
                        ctx.lineWidth = 2
                        ctx.strokeStyle = "white"
                        ctx.stroke()
                        ctx.font = "bold 14px sans-serif"
                        ctx.textAlign = "center"
                        ctx.textBaseline = "bottom"
                        ctx.lineWidth = 4
                        ctx.strokeStyle = "#202020"
                        ctx.strokeText(point.label, pos.x, pos.y - 12)
                        ctx.fillStyle = "white"
                        ctx.fillText(point.label, pos.x, pos.y - 12)
                    }
                    if (recommendations.length) drawRecommendations(ctx)
                }
                Timer {
                    interval: autopilotPointOverlay.history.length || autopilotPointOverlay.recommendations.length ? 80 : 33
                    repeat: true
                    running: scene3dView.visible && (autopilotBridge.waypoints.length > 0 || autopilotPointOverlay.history.length > 0
                                                       || autopilotPointOverlay.recommendations.length > 0)
                    onTriggered: autopilotPointOverlay.requestPaint()
                }
                Connections {
                    target: autopilotBridge
                    function onWaypointsChanged() { autopilotPointOverlay.requestPaint() }
                }
            }

            // verticalScale persistence (перенесено с develop, где было в qml/main.qml)
            Component.onCompleted: {
                if (rendererPersist.verticalScale !== scene3dView.verticalScale)
                    scene3dView.setVerticalScale(rendererPersist.verticalScale)
                _applyLoupeGate()
                _pushUsblNodes()
            }

            onVerticalScaleChanged: rendererPersist.verticalScale = scene3dView.verticalScale

            Settings {
                id: rendererPersist
                category: "scene3d/view"
                property real verticalScale: 1.0
            }
        }

        Repeater {
            model: 4

            delegate: Plot2D {
                id: slotPlot

                required property int index
                readonly property int slotIndex: index
                readonly property int slotLeafId: {
                    if (!workspace.store) return -1
                    var slotIds = workspace.store.slotContentIds
                    if (!slotIds || slotIndex >= slotIds.length) return -1
                    var cid = slotIds[slotIndex]
                    if (!cid) return -1
                    var rects = workspace.store.leafRects
                    for (var i = 0; i < rects.length; ++i)
                        if (rects[i].pane && rects[i].pane.contentId === cid)
                            return rects[i].leafId
                    return -1
                }
                readonly property var slotLeafRect: workspace.leafRectForId(slotLeafId)
                readonly property var slotHostItem: workspace.paneHostItemForLeaf(slotLeafId, "2D")
                property int registeredLeafId: -1

                inputState: workspace.inputState
                externalInputRouting: true
                parent: slotHostItem ? slotHostItem : renderRoot
                anchors.fill: parent
                visible: slotLeafRect !== null && slotHostItem !== null
                enabled: visible
                focus: false
                indx: slotIndex + 1
                is3dVisible: workspace.active3DHostItem !== null

                Component.onCompleted: {
                    setIndx(indx)
                    if (typeof core !== "undefined" && core && typeof core.registerPlot2D === "function")
                        core.registerPlot2D(slotPlot)
                    syncPlotRegistration()
                    restoreEchogramForThisSlot()
                }

                onSlotLeafIdChanged: {
                    syncPlotRegistration()
                    restoreEchogramForThisSlot()
                }

                onEchogramStateChanged: {
                    if (workspace.store && slotLeafId > 0)
                        workspace.store.captureEchogramState(slotPlot, slotLeafId)
                }

                onSettingsClicked: {
                    if (!workspace.store) return
                    if (slotLeafId > 0)
                        workspace.store.activeLeafId = slotLeafId
                    workspace.store.toggleEchogramSettings(slotPlot, qsTr("Echogram") + " " + indx, slotLeafId)
                }

                Component.onDestruction: {
                    if (registeredLeafId > 0 && workspace && typeof workspace.unregisterPlotItem === "function")
                        workspace.unregisterPlotItem(registeredLeafId, slotPlot)
                }

                function syncPlotRegistration() {
                    if (registeredLeafId > 0 && registeredLeafId !== slotLeafId && workspace && typeof workspace.unregisterPlotItem === "function") {
                        workspace.unregisterPlotItem(registeredLeafId, slotPlot)
                        registeredLeafId = -1
                    }

                    if (slotLeafId > 0 && workspace && typeof workspace.registerPlotItem === "function") {
                        workspace.registerPlotItem(slotLeafId, slotPlot)
                        registeredLeafId = slotLeafId
                    }
                }

                function restoreEchogramForThisSlot() {
                    if (!workspace.store || slotLeafId <= 0)
                        return
                    Qt.callLater(function() {
                        if (workspace.store && slotLeafId > 0)
                            workspace.store.restoreEchogramStateForLeaf(slotPlot, slotLeafId)
                    })
                }
            }
        }

        Plot2D {
            id: globalPopupPlot

            readonly property var slotHostItem: workspace.paneHostItemForLeaf(
                workspace.store ? workspace.store.globalPopupLeafId : -1, "2D")

            inputState: workspace.inputState
            externalInputRouting: true
            parent: slotHostItem ? slotHostItem : renderRoot
            anchors.fill: parent
            visible: slotHostItem !== null
            enabled: visible
            focus: false
            indx: 5
            is3dVisible: workspace.active3DHostItem !== null

            Component.onCompleted: {
                setIndx(5)
                if (typeof core !== "undefined" && core && typeof core.registerPlot2D === "function")
                    core.registerPlot2D(globalPopupPlot)
                if (workspace.store && typeof workspace.registerPlotItem === "function")
                    workspace.registerPlotItem(workspace.store.globalPopupLeafId, globalPopupPlot)
            }

            Component.onDestruction: {
                if (workspace && workspace.store && typeof workspace.unregisterPlotItem === "function")
                    workspace.unregisterPlotItem(workspace.store.globalPopupLeafId, globalPopupPlot)
            }

            onSettingsClicked: {
                if (!workspace.store) return
                workspace.store.activeLeafId = workspace.store.globalPopupLeafId
                workspace.store.toggleEchogramSettings(globalPopupPlot, qsTr("Global pop-up"), workspace.store.globalPopupLeafId)
            }
        }
    }

    Repeater {
        model: workspace.store.leafRectModel

        delegate: PaneFrame {
            required property var rectData
            paneRect: rectData
            store: workspace.store
            workspaceItem: workspace
        }
    }

    Rectangle {
        anchors.fill: parent
        visible: workspace.store.modePickerLeafId !== -1
        z: ZOrder.dragOverlay
        color: "#02061799"

        MouseArea {
            anchors.fill: parent
        }
    }

    Repeater {
        model: workspace.store.modePickerLeafId === -1 && workspace.store.maximizedLeafId === -1
               ? workspace.store.splitHandleModel : []

        delegate: Item {
            id: splitDragZone

            required property var handleData

            readonly property bool vertical: handleData.orientation === "vertical"
            // Active grab thickness around the split line. Wider = easier to
            // hit with a finger. Tunable from the "Test" settings group.
            readonly property real hitSize: AppPalette.splitHitSizePx
            readonly property bool isActiveResizeSplit: workspace.store.edgeResizeMovingSplitId === handleData.splitId
            property bool barRevealed: false
            readonly property int barHideMs: 1600
            readonly property bool barShown: barRevealed || barGrab.containsMouse || barGrab.resizing || isActiveResizeSplit || workspace.store.editableMode

            readonly property int barLength: Math.round(AppPalette.dragBarLengthPx * AppPalette.scale)
            readonly property int barThickness: Math.round(AppPalette.dragBarThicknessPx * AppPalette.scale)

            Timer {
                id: barHideTimer
                interval: splitDragZone.barHideMs
                onTriggered: splitDragZone.barRevealed = false
            }

            HoverHandler {
                id: zoneHover
                enabled: workspace.store.modePickerLeafId === -1
                         && !workspace.store.pointerOverSidebar
                onHoveredChanged: {
                    if (hovered) {
                        splitDragZone.barRevealed = true
                        barHideTimer.stop()
                    } else if (!barGrab.resizing) {
                        barHideTimer.restart()
                    }
                }
            }

            TapHandler {
                acceptedDevices: PointerDevice.TouchScreen
                onTapped: {
                    splitDragZone.barRevealed = true
                    barHideTimer.restart()
                }
                onDoubleTapped: splitDragZone._resetSplitToCentre()
            }

            x: vertical ? handleData.x - hitSize / 2 : handleData.x
            y: vertical ? handleData.y : handleData.y - hitSize / 2
            width: vertical ? hitSize : handleData.width
            height: vertical ? handleData.height : hitSize
            z: ZOrder.dropZoneHighlight

            Rectangle {
                id: ghostEdge
                visible: splitDragZone.isActiveResizeSplit
                         && workspace.store.edgeResizeGhostActive
                color: "#808080"
                opacity: 0.6
                radius: 2

                readonly property real ghostLocal:
                    workspace.store.edgeResizeGhostCoord
                    - (splitDragZone.vertical ? splitDragZone.x : splitDragZone.y)
                readonly property int bandThickness: 4

                width:  splitDragZone.vertical ? bandThickness : splitDragZone.width
                height: splitDragZone.vertical ? splitDragZone.height : bandThickness
                x: splitDragZone.vertical ? (ghostLocal - width / 2)  : 0
                y: splitDragZone.vertical ? 0 : (ghostLocal - height / 2)

                Behavior on x { NumberAnimation { duration: Anim.splitGhostMs; easing.type: Anim.splitGhostEasing } }
                Behavior on y { NumberAnimation { duration: Anim.splitGhostMs; easing.type: Anim.splitGhostEasing } }
                Behavior on opacity { NumberAnimation { duration: Anim.splitGhostMs } }
            }

            readonly property point cursorInZone: barGrab.pressed
                ? barGrab.mapToItem(splitDragZone, barGrab.mouseX, barGrab.mouseY)
                : Qt.point(splitDragZone.width / 2, splitDragZone.height / 2)

            KDragBar {
                id: splitResizeThumb
                orientation: splitDragZone.vertical ? "vertical" : "horizontal"
                barLength: splitDragZone.barLength
                barThickness: splitDragZone.barThickness

                readonly property bool tracking: barGrab.pressed

                hovered: barGrab.containsMouse || barGrab.resizing

                x: splitDragZone.vertical
                   ? (tracking ? splitDragZone.cursorInZone.x - width / 2
                               : (splitDragZone.width - width) / 2)
                   : (splitDragZone.width - width) / 2
                y: splitDragZone.vertical
                   ? (splitDragZone.height - height) / 2
                   : (tracking ? splitDragZone.cursorInZone.y - height / 2
                               : (splitDragZone.height - height) / 2)
                opacity: splitDragZone.barShown ? 0.95 : 0.0
                visible: opacity > 0.01

                Behavior on opacity { NumberAnimation { duration: 350; easing.type: Easing.OutCubic } }
            }

            MouseArea {
                id: barGrab

                property bool resizing: false
                readonly property int pad: Math.round(14 * AppPalette.scale)
                readonly property int barLen: splitDragZone.barLength

                enabled: splitDragZone.barShown && workspace.store.modePickerLeafId === -1
                acceptedButtons: Qt.LeftButton
                hoverEnabled: true
                preventStealing: true
                cursorShape: resizing
                             ? Qt.ClosedHandCursor
                             : (splitDragZone.vertical ? Qt.SplitHCursor : Qt.SplitVCursor)

                width:  splitDragZone.vertical ? splitDragZone.width : (barLen + 2 * pad)
                height: splitDragZone.vertical ? (barLen + 2 * pad) : splitDragZone.height
                x: (splitDragZone.width - width) / 2
                y: (splitDragZone.height - height) / 2

                function pointerInWorkspace(mouse) {
                    return barGrab.mapToItem(workspace, mouse.x, mouse.y)
                }

                function startResize(mouse) {
                    var p = pointerInWorkspace(mouse)
                    var nearest = workspace.store.nearestSplitHandleAtPoint(p.x, p.y, handleData.orientation, 18)
                    var splitId = nearest ? nearest.splitId : handleData.splitId
                    var orientation = nearest ? nearest.orientation : handleData.orientation
                    resizing = workspace.store.beginResizeForSplitHandle(splitId, orientation, p.x, p.y)
                    if (resizing)
                        workspace.store.updateEdgeResizePreview(p.x, p.y)
                }

                onPressed: function(mouse) {
                    splitDragZone.barRevealed = true
                    barHideTimer.stop()
                    startResize(mouse)
                }

                onPositionChanged: function(mouse) {
                    if (!pressed || !resizing)
                        return
                    var p = pointerInWorkspace(mouse)
                    workspace.store.updateEdgeResizePreview(p.x, p.y)
                }

                onReleased: {
                    if (resizing)
                        workspace.store.commitEdgeResize()
                    resizing = false
                    barHideTimer.restart()
                }

                onCanceled: {
                    if (resizing)
                        workspace.store.cancelEdgeResizePreview()
                    resizing = false
                    barHideTimer.restart()
                }

                onDoubleClicked: function(mouse) {
                    splitDragZone._resetSplitToCentre()
                    mouse.accepted = true
                }
            }

            function _resetSplitToCentre() {
                if (barGrab.resizing) {
                    workspace.store.cancelEdgeResizePreview()
                    barGrab.resizing = false
                }
                workspace.store.setSplitRatioById(splitDragZone.handleData.splitId, 0.5)
            }
        }
    }

    Rectangle {
        visible: workspace.store.dragActive
        width: 22
        height: 24
        radius: 6
        x: workspace.store.dragCursor.x - width / 2
        y: workspace.store.dragCursor.y - height / 2
        color: "#1E40AF"
        border.color: "#BFDBFE"
        z: ZOrder.dragOverlay
        opacity: 0.9

        Text {
            anchors.centerIn: parent
            text: "::"
            color: AppPalette.text
            font.pixelSize: 11
            font.bold: true
        }
    }
}
