pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import kqml_types 1.0

Rectangle {
    id: panel
    objectName: "fishingJournalPanel"
    required property var journal
    required property var sync
    signal closeRequested()
    readonly property bool pointerInside: hover.hovered
    readonly property var trip: journal.session
    readonly property bool fishing: !!trip.id
    readonly property int touch: Math.max(42, Tokens.controlHLg)
    property int tab: 0
    property string form: ""
    property var record: ({})
    property int selectedRod: 1
    property int filterTrip: 0
    property int filterPlace: 0
    property bool incompleteOnly: false
    property string notice: ""
    property bool warning: false
    property double now: Date.now()
    color: AppPalette.bgDeep
    border.color: AppPalette.border
    clip: true

    function inform(message, failed = false) {
        warning = failed
        notice = message
        clearNotice.restart()
    }
    function saved(ok, message) {
        if (!ok) {
            inform(journal.error || qsTr("Проверьте данные записи."), true)
            return false
        }
        form = ""
        inform(message)
        return true
    }
    function back() {
        const page = body.item as CarpSpotPanel
        if (form === "carp" && page && page.back())
            return
        if (form)
            form = ""
        else
            closeRequested()
    }
    function openForm(kind, item, rod = 1) {
        notice = ""
        // Preserve the reviewed event/entry even if a background import refreshes the database.
        record = Object.assign({}, item || {})
        selectedRod = rod
        form = kind
    }
    function history(sessionId, placeId, incomplete = false) {
        filterTrip = sessionId
        filterPlace = placeId
        incompleteOnly = incomplete
        form = ""
        tab = 1
    }
    function when(ms) {
        return ms ? Qt.formatDateTime(new Date(Number(ms)), "dd.MM.yy  HH:mm") : "—"
    }
    function duration(ms) {
        const minutes = Math.max(0, Math.floor(ms / 60000))
        return qsTr("%1 ч %2 мин").arg(Math.floor(minutes / 60)).arg(minutes % 60)
    }
    function coords(p) {
        return Number(p.lat).toFixed(6) + ", " + Number(p.lon).toFixed(6)
    }
    function slot(p) {
        return p.slot ? qsTr("Точка %1").arg(p.slot) : qsTr("Свои координаты")
    }
    function tripTitle(t) {
        return (t.title || qsTr("Озеро %1").arg(t.lake)) + " · " + when(t.startedMs)
    }
    function byId(items, key) {
        for (const item of items)
            if (item.id === key)
                return item
        return {}
    }
    function totals(s) {
        return qsTr("Завозов %1 · поклёвок %2 · без поклёвки %3\nКарпов %4 · другой рыбы %5 · %6 кг")
            .arg(s.deployments || 0).arg(s.bites || 0).arg(s.blank || 0)
            .arg(s.carp || 0).arg(s.other || 0).arg(Number(s.weightKg || 0).toFixed(2))
    }
    function outcome(value) {
        switch (value) {
        case "carp": return qsTr("Карп")
        case "other": return qsTr("Другая рыба")
        case "lost": return qsTr("Сход")
        case "miss": return qsTr("Холостая поклёвка")
        case "blank": return qsTr("Без поклёвки")
        case "later": return qsTr("Итог не указан")
        case "feed": return qsTr("Докорм")
        default: return qsTr("В воде")
        }
    }
    function blankWarning(place) {
        if (place.bites || !place.blank)
            return ""
        if (place.confirmedHours >= 8)
            return qsTr("Без поклёвок за %1 уд.-ч. Проверьте прежние результаты перед выбором.").arg(Number(place.confirmedHours).toFixed(1))
        return qsTr("Завозов без поклёвки — %1. Пока мало данных для оценки.").arg(place.blank)
    }
    function reveal(field) {
        const y = field.mapToItem(scroller.contentItem, 0, field.height).y + Tokens.spaceMd
        if (y > scroller.contentY + scroller.height)
            scroller.contentY = y - scroller.height
    }

    Component.onCompleted: journal.refresh()
    onFormChanged: {
        InputMethod.hide()
        scroller.contentY = 0
    }
    onTabChanged: scroller.contentY = 0
    Timer { id: clearNotice; interval: 6000; onTriggered: panel.notice = "" }
    Timer {
        interval: 30000
        repeat: true
        running: panel.visible && Application.state === Qt.ApplicationActive
        onTriggered: {
            panel.now = Date.now()
            if (!panel.form && panel.fishing)
                panel.journal.refresh()
        }
    }
    HoverHandler { id: hover }
    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.AllButtons
        onWheel: wheel => wheel.accepted = true
    }

    component Copy: Text {
        width: parent ? parent.width : 0
        textFormat: Text.PlainText
        wrapMode: Text.Wrap
        color: AppPalette.textSecond
        font.pixelSize: Tokens.fontBase
    }
    component Heading: Copy {
        font.bold: true
        font.pixelSize: Tokens.fontLg
        color: AppPalette.textStrong
    }
    component Hint: Copy {
        visible: text.length > 0
        color: AppPalette.linkIdleText
    }
    component Action: KButton {
        property bool primary: false
        width: parent ? parent.width : 0
        height: panel.touch
        horizontalPadding: Tokens.spaceSm
        cornerRadius: Tokens.radiusLg
        normalBg: primary ? AppPalette.accentBg : AppPalette.chipRaised
        hoverBg: primary ? AppPalette.accentBgHover : AppPalette.chipRaisedHover
        textColor: danger ? AppPalette.dangerText : primary ? AppPalette.accentText : AppPalette.textStrong
    }
    component Field: TextField {
        width: parent ? parent.width : 0
        height: panel.touch
        color: AppPalette.text
        font.pixelSize: Tokens.fontLg
        placeholderTextColor: AppPalette.textSecond
        leftPadding: Tokens.spaceMd
        maximumLength: 160
        selectByMouse: true
        Accessible.name: placeholderText
        background: Rectangle {
            color: AppPalette.bg
            radius: Tokens.radiusMd
            border.color: parent.activeFocus ? AppPalette.accentBorder : AppPalette.border
        }
        onActiveFocusChanged: if (activeFocus) panel.reveal(this)
    }
    component TimeField: Field {
        property double initial: 0
        readonly property string pattern: "dd.MM.yyyy HH:mm:ss"
        readonly property string original: initial ? Qt.formatDateTime(new Date(initial), pattern) : ""
        text: original
        placeholderText: qsTr("Сейчас или ДД.ММ.ГГГГ ЧЧ:ММ:СС")
        inputMethodHints: Qt.ImhNoPredictiveText
        maximumLength: 19

        function read() {
            if (text === original)
                return initial
            if (!text.trim())
                return 0
            const d = Date.fromLocaleString(Qt.locale("ru_RU"), text.trim(), pattern)
            if (!isNaN(d.getTime()) && Qt.formatDateTime(d, pattern) === text.trim())
                return d.getTime()
            panel.inform(qsTr("Введите дату и время по образцу %1.").arg(Qt.formatDateTime(new Date(), pattern)), true)
            return -1
        }
    }
    component Box: Frame {
        width: parent ? parent.width : 0
        padding: Tokens.spaceLg
        background: Rectangle {
            color: AppPalette.card
            radius: Tokens.radiusLg
        }
    }
    component Stack: Column {
        width: parent ? parent.width : 0
        spacing: Tokens.spaceMd
    }
    component Choice: KCombo {
        width: parent ? parent.width : 0
        height: panel.touch
        fontPixelSize: Tokens.fontBase
    }
    component Pair: Row {
        width: parent.width
        spacing: Tokens.spaceMd
        readonly property real half: (width - spacing) / 2
    }
    component Stats: Box {
        id: stat
        required property var values
        Stack {
            Row {
                width: parent.width
                Repeater {
                    model: [qsTr("Завозы"), qsTr("Поклёвки"), qsTr("Карпы")]
                    delegate: Column {
                        required property string modelData
                        required property int index
                        width: parent.width / 3
                        Heading {
                            horizontalAlignment: Text.AlignHCenter
                            font.pixelSize: Tokens.fontXxl
                            text: [stat.values.deployments, stat.values.bites, stat.values.carp][parent.index] || "0"
                        }
                        Copy { text: parent.modelData; horizontalAlignment: Text.AlignHCenter; font.pixelSize: Tokens.fontSm }
                    }
                }
            }
            Copy {
                horizontalAlignment: Text.AlignHCenter
                text: qsTr("%1 кг · %2 уд.-ч · докормов %3").arg(Number(stat.values.weightKg || 0).toFixed(2))
                    .arg(Number(stat.values.activeHours || 0).toFixed(1)).arg(stat.values.feed || 0)
            }
        }
    }

    Column {
        id: header
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.margins: Tokens.spaceLg
        spacing: Tokens.spaceMd
        Row {
            width: parent.width
            spacing: Tokens.spaceSm
            Action {
                id: backButton
                visible: !!panel.form
                width: visible ? panel.touch : 0
                text: "‹"
                fontPixelSize: Tokens.fontXxl
                Accessible.name: qsTr("Назад")
                onClicked: panel.back()
            }
            Heading {
                width: parent.width - panel.touch - backButton.width - finderButton.width - 2 * parent.spacing
                height: panel.touch
                font.pixelSize: Tokens.fontXl
                verticalAlignment: Text.AlignVCenter
                elide: Text.ElideRight
                maximumLineCount: 1
                text: panel.form === "carp" ? "CarpSpot AI"
                     : panel.form === "deploy" ? qsTr("Завоз")
                     : panel.form === "result" ? qsTr("Результат завоза")
                     : panel.form === "rename" ? qsTr("Название места")
                     : panel.form === "end" ? qsTr("Завершить рыбалку?")
                     : panel.form === "dismiss" ? qsTr("Пропустить событие?") : qsTr("Рыбалка")
            }
            Action {
                id: finderButton
                objectName: "openCarpSpot"
                visible: !panel.form
                width: visible ? Math.min(parent.width * 0.47, 118 * AppPalette.scale) : 0
                text: "CarpSpot AI"
                primary: true
                onClicked: panel.openForm("carp", {})
            }
            Action {
                width: panel.touch
                text: "×"
                fontPixelSize: Tokens.fontXxl
                Accessible.name: qsTr("Закрыть журнал")
                onClicked: panel.closeRequested()
            }
        }
        KTabBar {
            visible: !panel.form
            width: parent.width
            buttonHeight: panel.touch
            fontPixelSize: Tokens.fontBase
            options: [
                { label: qsTr("Сейчас"), value: 0 },
                { label: qsTr("Журнал"), value: 1 },
                { label: qsTr("Места"), value: 2 }
            ]
            currentValue: panel.tab
            onValueSelected: value => {
                if (value === 1)
                    panel.history(panel.trip.id || 0, 0)
                else
                    panel.tab = value
            }
        }
        Copy {
            visible: !!text
            text: panel.form === "carp" ? "" : panel.notice || panel.journal.error
            color: panel.warning || !panel.notice ? AppPalette.linkDownText : AppPalette.linkOkText
        }
    }
    Flickable {
        id: scroller
        anchors.left: header.left
        anchors.right: header.right
        anchors.top: header.bottom
        anchors.topMargin: Tokens.spaceMd
        anchors.bottom: parent.bottom
        contentWidth: width
        contentHeight: body.height + Tokens.spaceXl
        boundsBehavior: Flickable.StopAtBounds
        clip: true
        ScrollBar.vertical: ScrollBar {}
        onHeightChanged: {
            const field = Window.window ? Window.window.activeFocusItem : null
            if (field && field instanceof TextField)
                panel.reveal(field)
        }
        Loader {
            id: body
            width: scroller.width
            sourceComponent: panel.form === "carp" ? carpPage
                           : panel.form === "deploy" ? deployment
                           : panel.form === "result" ? resultForm
                           : panel.form === "rename" ? renameForm
                           : panel.form ? confirmation
                           : panel.tab === 1 ? logBook
                           : panel.tab === 2 ? places : activeTrip
        }
    }
    FileDialog {
        id: csv
        title: qsTr("Сохранить журнал рыбалок")
        fileMode: FileDialog.SaveFile
        nameFilters: [qsTr("Таблица CSV (*.csv)")]
        defaultSuffix: "csv"
        onAccepted: panel.saved(panel.journal.exportCsv(selectedFile), qsTr("Журнал сохранён."))
    }

    Component {
        id: carpPage
        CarpSpotPanel {
            advisor: carpSpot
            sync: panel.sync
            journal: panel.journal
            onMapRequested: panel.closeRequested()
            onFieldFocused: field => panel.reveal(field)
            onScrollRequested: y => scroller.contentY = Math.max(0, Math.min(y, scroller.contentHeight - scroller.height))
            onDeployRequested: target => panel.openForm("deploy", target)
        }
    }

    Component {
        id: activeTrip
        Stack {
            spacing: Tokens.spaceLg
            Box {
                visible: !panel.fishing
                Stack {
                    Heading { text: qsTr("Новая рыбалка") }
                    Copy { text: qsTr("Журнал сохраняется на телефоне. Рыбалка продолжится после перезапуска приложения.") }
                    Field {
                        id: titleField
                        objectName: "fishingTitle"
                        placeholderText: qsTr("Название или заметка")
                        maximumLength: 80
                    }
                    Pair {
                        Column {
                            width: parent.half
                            spacing: Tokens.spaceXs
                            Copy { text: qsTr("Озеро STM32") }
                            KSpinBox {
                                id: lake
                                objectName: "fishingLake"
                                width: parent.width
                                height: panel.touch
                                from: 0
                                to: 9
                                editable: false
                                Component.onCompleted: value = Math.max(0, panel.sync.currentLake)
                            }
                        }
                        Column {
                            width: parent.half
                            spacing: Tokens.spaceXs
                            Copy { text: qsTr("Удилищ") }
                            KSpinBox {
                                id: rodCount
                                objectName: "fishingRodCount"
                                width: parent.width
                                height: panel.touch
                                from: 1
                                to: 12
                                value: 3
                                editable: false
                            }
                        }
                    }
                    Hint {
                        text: panel.sync.currentLake >= 0 && panel.sync.currentLake !== lake.value
                            ? qsTr("Сейчас на кораблике выбрано озеро %1.").arg(panel.sync.currentLake) : ""
                    }
                    Copy { text: qsTr("Начало по местному времени") }
                    TimeField { id: startTime }
                    Action {
                        objectName: "startFishingSession"
                        primary: true
                        text: qsTr("Начать рыбалку")
                        onClicked: {
                            const start = startTime.read()
                            if (start >= 0 && panel.saved(panel.journal.startSession(lake.value, titleField.text, rodCount.value, start), qsTr("Рыбалка началась."))) {
                                panel.now = Date.now()
                                startTime.clear()
                                titleField.clear()
                                scroller.contentY = 0
                            }
                        }
                    }
                }
            }
            Stack {
                visible: panel.fishing
                Heading {
                    color: AppPalette.linkOkText
                    text: panel.trip.title || qsTr("Рыбалка идёт")
                }
                Copy {
                    text: panel.fishing ? qsTr("Озеро %1 · с %2 · %3").arg(panel.trip.lake).arg(panel.when(panel.trip.startedMs))
                        .arg(panel.duration(panel.now - panel.trip.startedMs)) : ""
                }
                Stats { values: panel.journal.stats }
                Action {
                    visible: !!panel.journal.stats.later
                    text: qsTr("Указать пропущенные итоги · %1").arg(panel.journal.stats.later || 0)
                    onClicked: panel.history(panel.trip.id, 0, true)
                }
                Hint {
                    text: panel.fishing && panel.sync.currentLake >= 0 && panel.sync.currentLake !== panel.trip.lake
                        ? qsTr("Кораблик на другом озере (%1). Проверьте номер перед записью.").arg(panel.sync.currentLake) : ""
                }
            }
            Copy { text: panel.sync.status; font.pixelSize: Tokens.fontMd }
            Hint {
                text: panel.journal.gaps ? qsTr("Пропусков в журнале карты — %1. Добавьте недостающие завозы вручную.").arg(panel.journal.gaps) : ""
            }
            Box {
                id: queue
                readonly property var events: panel.journal.pending
                readonly property var event: events[eventSelector.currentIndex] || events[0] || ({})
                visible: !!events.length
                Stack {
                    Heading { text: qsTr("С кораблика · %1").arg(queue.events.length) }
                    Choice {
                        id: eventSelector
                        visible: queue.events.length > 1
                        model: queue.events.map(e => panel.when(e.timeMs) + " · " + panel.slot(e))
                    }
                    Copy {
                        text: queue.visible ? qsTr("Озеро %1 · %2 · %3\n%4").arg(queue.event.lake)
                              .arg(panel.slot(queue.event)).arg(panel.when(queue.event.timeMs)).arg(panel.coords(queue.event)) : ""
                    }
                    Hint { text: queue.event.utcMs ? "" : qsTr("Показано время загрузки. Уточните время завоза.") }
                    Pair {
                        Action {
                            objectName: "reviewFishingEvent"
                            width: parent.half
                            text: qsTr("Разобрать")
                            primary: true
                            onClicked: panel.openForm("deploy", queue.event)
                        }
                        Action {
                            width: parent.half
                            text: qsTr("Пропустить")
                            onClicked: panel.openForm("dismiss", queue.event)
                        }
                    }
                    Copy {
                        font.pixelSize: Tokens.fontSm
                        text: qsTr("Можно вернуться позже. Событие останется в очереди.")
                    }
                }
            }
            Repeater {
                model: panel.journal.rods
                delegate: Box {
                    id: rodBox
                    required property var modelData
                    readonly property bool inUse: !!modelData.entryId
                    Stack {
                        Heading {
                            text: qsTr("Удилище %1 · %2").arg(rodBox.modelData.rod)
                                .arg(rodBox.inUse ? panel.slot(rodBox.modelData) : qsTr("свободно"))
                        }
                        Copy {
                            visible: rodBox.inUse
                            text: rodBox.inUse ? qsTr("%1 · %2 в воде").arg(rodBox.modelData.name)
                                .arg(panel.duration(panel.now - rodBox.modelData.startedMs)) : ""
                        }
                        Pair {
                            Action {
                                objectName: "recordResult" + rodBox.modelData.rod
                                width: parent.half
                                text: qsTr("Результат")
                                visible: rodBox.inUse
                                primary: true
                                onClicked: panel.openForm("result", rodBox.modelData)
                            }
                            Action {
                                objectName: "recordDeploy" + rodBox.modelData.rod
                                width: rodBox.inUse ? parent.half : parent.width
                                text: rodBox.inUse ? qsTr("Перезавоз") : qsTr("Завоз")
                                onClicked: panel.openForm("deploy", {}, rodBox.modelData.rod)
                            }
                        }
                    }
                }
            }
            Copy {
                visible: panel.fishing
                text: qsTr("Первый завоз начинает отсчёт. При перезавозе можно указать итог предыдущего или оставить его на потом. Поклёвки считаются только по подтверждённым итогам.")
            }
            Action {
                visible: panel.fishing
                objectName: "endFishingSession"
                text: qsTr("Завершить рыбалку")
                onClicked: panel.openForm("end", panel.trip)
            }
        }
    }

    Component {
        id: confirmation
        Stack {
            readonly property bool ending: panel.form === "end"
            Copy {
                text: parent.ending
                    ? qsTr("Завозы в воде закроются без указанного итога. Результаты можно внести в журнал позже. События с кораблика останутся в очереди.")
                    : qsTr("%1 · %2. Событие уйдёт из очереди без записи завоза. Пропускайте только дубликаты или рейсы без снасти и докорма.")
                        .arg(panel.slot(panel.record)).arg(panel.when(panel.record.timeMs))
            }
            Action {
                objectName: "confirmFishingAction"
                text: parent.ending ? qsTr("Завершить и сохранить") : qsTr("Пропустить событие")
                danger: !parent.ending
                primary: parent.ending
                onClicked: {
                    if (parent.ending)
                        panel.saved(panel.journal.endSession(), qsTr("Рыбалка сохранена в журнале."))
                    else
                        panel.saved(panel.journal.dismiss(panel.record.id), qsTr("Событие пропущено."))
                }
            }
            Action { text: qsTr("Отмена"); onClicked: panel.back() }
        }
    }


    Component {
        id: deployment
        Stack {
            id: drop
            readonly property bool fromBoat: !!panel.record.id
            readonly property bool suggested: !!panel.record.carpSpot
            readonly property int lakeId: fromBoat || suggested ? panel.record.lake : panel.trip.lake
            // Freeze the selection while editing. A new snapshot must not silently
            // move an open form to another place with the same slot number.
            property var snapshots: []
            property var trips: []
            readonly property var target: trips[sessionPicker.currentIndex] || ({})
            readonly property var point: fromBoat || suggested ? panel.record : snapshots[pointPicker.currentIndex] || ({})
            readonly property bool manual: !fromBoat && !suggested && !point.slot
            readonly property double lat: manual ? Number(latitude.text.trim().replace(",", ".")) : Number(point.lat)
            readonly property double lon: manual ? Number(longitude.text.trim().replace(",", ".")) : Number(point.lon)
            readonly property bool hasCoordinates: (!manual || (!!latitude.text.trim() && !!longitude.text.trim()))
                && isFinite(lat) && isFinite(lon) && Math.abs(lat) <= 90 && Math.abs(lon) <= 180
            readonly property var near: hasCoordinates ? panel.journal.nearby(lakeId, lat, lon) : []
            readonly property var warnings: near.filter(place => place.distanceM <= 7 && place.confirmedHours >= 8 && !place.bites && place.id !== selected.id)
            readonly property var selected: near[attach.currentIndex - 1] || ({})
            readonly property var oldRod: panel.journal.rods[rodInput.value - 1] || ({})
            readonly property bool replacing: !feed.checked && target.id === panel.trip.id && !!oldRod.entryId
                && (!fromBoat || panel.record.timeMs >= oldRod.startedMs)
            readonly property bool reassigned: replacing && point.slot && point.slot === oldRod.slot
                && (point.lat !== oldRod.lat || point.lon !== oldRod.lon)
            readonly property bool stale: !!point.slot && !fromBoat && !panel.journal.waypoints.some(p =>
                p.lake === lakeId && p.slot === point.slot && p.lat === point.lat && p.lon === point.lon)
            Component.onCompleted: {
                const list = []
                for (const t of panel.journal.sessions)
                    if (t.lake === lakeId && (fromBoat || panel.trip.id === t.id))
                        list.push(Object.assign({}, t))
                trips = list
                const pts = []
                for (const p of panel.journal.waypoints)
                    if (p.lake === lakeId)
                        pts.push(Object.assign({}, p))
                snapshots = pts
                if (!fromBoat && oldRod.slot)
                    pointPicker.currentIndex = Math.max(0, pts.findIndex(p => p.slot === oldRod.slot))
                if (fromBoat)
                    for (let i = 0; i < trips.length; ++i)
                        if (trips[i].startedMs <= panel.record.timeMs && (!trips[i].endedMs || trips[i].endedMs >= panel.record.timeMs)) {
                            sessionPicker.currentIndex = i
                            break
                        }
            }
            onLatChanged: attach.currentIndex = 0
            onLonChanged: attach.currentIndex = 0

            function submit() {
                const ms = eventTime.read()
                if (ms < 0)
                    return
                if (fromBoat && !ms) {
                    panel.inform(qsTr("Укажите фактическое время завоза."), true)
                    return
                }
                const prevId = replacing ? oldRod.entryId : 0
                const data = {
                    sessionId: target.id, rod: feed.checked ? 0 : rodInput.value, feedOnly: feed.checked,
                    slot: point.slot || 0, lat: lat, lon: lon, timeMs: ms || Date.now(),
                    note: note.text, placeId: selected.id || 0
                }
                if (fromBoat)
                    data.pendingId = panel.record.id
                // A manual recommendation keeps its reviewed coordinates fixed. No boat event id.
                if (suggested && !data.feedOnly && lat === panel.record.lat && lon === panel.record.lon)
                    data.extra = {carpSpot: panel.record.carpSpot}
                if (!panel.saved(panel.journal.deploy(data), data.feedOnly ? qsTr("Докорм записан.") : qsTr("Завоз записан.")))
                    return
                const previous = panel.byId(panel.journal.entries, prevId)
                if (previous.outcome === "later") {
                    panel.openForm("result", previous)
                    panel.inform(qsTr("Новый завоз записан. Укажите итог предыдущего или вернитесь к нему позже."))
                }
            }

            Heading { text: qsTr("Озеро %1").arg(drop.lakeId) }
            Choice {
                id: sessionPicker
                visible: drop.fromBoat && drop.trips.length > 0
                model: drop.trips.map(t => panel.tripTitle(t))
                onActivated: rodInput.value = 1
            }
            Hint {
                text: !drop.trips.length ? qsTr("На этом озере ещё нет рыбалок. Начните рыбалку с датой до завоза.")
                    : drop.target.endedMs ? qsTr("Запись в завершённую рыбалку до %1.").arg(panel.when(drop.target.endedMs)) : ""
            }
            Hint {
                text: !drop.fromBoat && !drop.suggested && panel.sync.currentLake !== drop.lakeId && drop.snapshots.length
                    ? qsTr("Точки из памяти телефона. Проверьте координаты перед записью.") : ""
            }
            Choice {
                id: pointPicker
                objectName: "deployPoint"
                visible: !drop.fromBoat && !drop.suggested
                model: drop.snapshots.map(p => panel.slot(p) + " · " + p.name).concat([qsTr("Ввести координаты")])
            }
            Heading { visible: drop.fromBoat; text: panel.slot(drop.point) }
            Heading { visible: drop.suggested; text: "CarpSpot AI · " + (drop.point.name || "") }
            Copy {
                visible: drop.suggested
                text: qsTr("Запишите уже выполненный завоз. Если событие пришло с кораблика, подтвердите его в очереди, чтобы избежать дубля.")
            }
            Copy { visible: !drop.manual; text: panel.coords(drop.point) }
            Copy {
                visible: drop.fromBoat && drop.point.actualLat != null && drop.point.actualLon != null
                text: qsTr("Сброс по GPS · %1, %2").arg(Number(drop.point.actualLat).toFixed(6)).arg(Number(drop.point.actualLon).toFixed(6))
            }
            Hint {
                text: drop.stale ? qsTr("Точка на кораблике изменилась. Вы видите прежние координаты. Откройте завоз заново, чтобы выбрать новые.")
                    : drop.reassigned ? qsTr("Номер тот же, но координаты изменились. Прежний завоз сохранится у старого места.") : ""
            }
            Field {
                id: latitude
                objectName: "manualLatitude"
                visible: drop.manual
                placeholderText: qsTr("Широта, например 50.123456")
                inputMethodHints: Qt.ImhFormattedNumbersOnly
            }
            Field {
                id: longitude
                objectName: "manualLongitude"
                visible: drop.manual
                placeholderText: qsTr("Долгота, например 30.123456")
                inputMethodHints: Qt.ImhFormattedNumbersOnly
            }
            KSwitch {
                id: feed
                objectName: "fishingFeedOnly"
                width: parent.width
                height: panel.touch
                text: qsTr("Только докорм")
            }
            Pair {
                visible: !feed.checked
                Heading {
                    width: parent.half
                    height: panel.touch
                    verticalAlignment: Text.AlignVCenter
                    text: qsTr("Удилище")
                }
                KSpinBox {
                    id: rodInput
                    objectName: "deployRod"
                    width: parent.half
                    height: panel.touch
                    editable: false
                    from: 1
                    to: drop.target.rodCount || 12
                    value: panel.selectedRod
                }
            }
            Copy {
                visible: feed.checked || drop.replacing
                text: feed.checked ? qsTr("Докорм не меняет состояние удилищ.")
                    : qsTr("Сейчас в воде — %1, %2. Укажите итог предыдущего завоза после сохранения.").arg(panel.slot(drop.oldRod)).arg(drop.oldRod.name || "")
            }
            Copy { text: qsTr("Местное время завоза") }
            TimeField {
                id: eventTime
                objectName: "deployTime"
                initial: drop.fromBoat ? (panel.record.utcMs || 0) : 0
                placeholderText: drop.fromBoat ? qsTr("ДД.ММ.ГГГГ ЧЧ:ММ:СС") : qsTr("Сейчас или ДД.ММ.ГГГГ ЧЧ:ММ:СС")
            }
            Hint {
                text: drop.fromBoat && !panel.record.utcMs ? qsTr("Кораблик не записал время. Укажите его вручную. Событие загружено %1.").arg(panel.when(panel.record.timeMs)) : ""
            }
            Field { id: note; placeholderText: qsTr("Насадка, прикормка или заметка") }
            Box {
                visible: !!drop.near.length
                Stack {
                    Heading { text: qsTr("Места в радиусе 50 м") }
                    Copy {
                        text: qsTr("Совпавшие координаты сохраняют историю. До 3 м проверьте совпадение. В 3–7 м сверьте ещё и глубину. Разные стороны бровки оставьте раздельно.")
                    }
                    Choice {
                        id: attach
                        model: [qsTr("По координатам завоза")].concat(drop.near.map(p =>
                            qsTr("%1 · %2 м").arg(p.name).arg(Number(p.distanceM).toFixed(1))))
                    }
                    Hint {
                        text: drop.warnings.length
                            ? qsTr("Рядом — %1 в %2 м. %3").arg(drop.warnings[0].name).arg(Number(drop.warnings[0].distanceM).toFixed(1))
                              .arg(panel.blankWarning(drop.warnings[0])) : ""
                    }
                    Repeater {
                        model: drop.selected.id ? [drop.selected] : drop.near.slice(0, 3)
                        delegate: Stack {
                            id: oldPlace
                            required property var modelData
                            Copy {
                                text: qsTr("%1 · %2 м · %3 ч · поклёвок %4").arg(oldPlace.modelData.name)
                                    .arg(Number(oldPlace.modelData.distanceM).toFixed(1))
                                    .arg(Number(oldPlace.modelData.confirmedHours).toFixed(1)).arg(oldPlace.modelData.bites)
                            }
                            Hint { text: oldPlace.modelData.id === drop.selected.id || oldPlace.modelData.confirmedHours < 8
                                ? panel.blankWarning(oldPlace.modelData) : "" }
                        }
                    }
                }
            }
            Action {
                objectName: "saveDeployment"
                primary: true
                enabled: !!drop.target.id && drop.hasCoordinates
                text: feed.checked ? qsTr("Записать докорм") : drop.replacing ? qsTr("Записать перезавоз") : qsTr("Записать завоз")
                onClicked: drop.submit()
            }
            Action { text: qsTr("Вернуться позже"); onClicked: panel.back() }
        }
    }

    Component {
        id: resultForm
        Stack {
            id: resultView
            readonly property var entry: panel.record
            readonly property bool deferred: entry.outcome === "later" || entry.outcome === "active"
            property string selected: deferred ? "" : entry.outcome
            readonly property bool caught: selected === "carp" || selected === "other"
            Heading { text: qsTr("Удилище %1 · %2").arg(resultView.entry.rod).arg(panel.slot(resultView.entry)) }
            Copy {
                text: qsTr("%1 · завоз %2").arg(resultView.entry.name || "").arg(panel.when(resultView.entry.startedMs))
            }
            Copy { text: panel.coords(resultView.entry) }
            Flow {
                id: outcomes
                width: parent.width
                spacing: Tokens.spaceSm
                Repeater {
                    model: ["carp", "other", "lost", "miss", "blank", "later"]
                    delegate: Action {
                        id: resultChoice
                        required property string modelData
                        objectName: "outcome_" + modelData
                        width: outcomes.width >= 330 * AppPalette.scale ? (outcomes.width - outcomes.spacing) / 2 : outcomes.width
                        primary: resultView.selected === modelData
                        text: panel.outcome(modelData)
                        onClicked: resultView.selected = modelData
                    }
                }
            }
            Field {
                id: species
                placeholderText: qsTr("Вид рыбы")
                visible: resultView.selected === "other"
                text: resultView.entry.species || ""
            }
            Field {
                id: weight
                objectName: "catchWeight"
                visible: resultView.caught
                placeholderText: qsTr("Вес, кг · можно оставить пустым")
                inputMethodHints: Qt.ImhFormattedNumbersOnly
                maximumLength: 8
                text: resultView.entry.weightKg ? String(resultView.entry.weightKg) : ""
            }
            Copy { text: qsTr("Местное время поклёвки или снятия снасти") }
            TimeField { id: resultTime; initial: Number(resultView.entry.endedMs || 0) }
            Hint {
                text: resultView.entry.outcome === "later"
                    ? qsTr("Сейчас указано время закрытия завоза. Уточните время поклёвки, если оно известно.") : ""
            }
            Field {
                id: resultNote
                placeholderText: qsTr("Заметка")
                text: resultView.entry.note || ""
            }
            Action {
                objectName: "saveFishingResult"
                text: qsTr("Сохранить итог")
                primary: true
                enabled: !!resultView.selected
                onClicked: {
                    const ms = resultTime.read()
                    if (ms < 0)
                        return
                    const value = resultView.caught ? weight.text.trim().replace(",", ".") : ""
                    if (value && (!/^\d*\.?\d+$/.test(value) || Number(value) <= 0)) {
                        panel.inform(qsTr("Укажите вес в килограммах или оставьте поле пустым."), true)
                        return
                    }
                    const result = {
                        outcome: resultView.selected, weightKg: Number(value), note: resultNote.text,
                        species: resultView.selected === "other" ? species.text : ""
                    }
                    if (ms)
                        result.timeMs = ms
                    const id = resultView.entry.id
                    const ok = resultView.deferred ? panel.journal.result(id, result) : panel.journal.edit(id, result)
                    panel.saved(ok, qsTr("Итог завоза сохранён."))
                }
            }
            Action {
                text: resultView.entry.outcome === "later" ? qsTr("Указать позже") : qsTr("Отмена")
                onClicked: panel.back()
            }
        }
    }

    Component {
        id: logBook
        Stack {
            id: log
            property int limit: 25
            readonly property var trips: panel.journal.sessions
            readonly property var place: panel.byId(panel.journal.places, panel.filterPlace)
            readonly property var selected: panel.byId(trips, panel.filterTrip)
            readonly property var displayed: {
                const rows = []
                for (const e of panel.journal.entries) {
                    if (panel.filterTrip && panel.filterTrip !== e.sessionId)
                        continue
                    if (panel.filterPlace && panel.filterPlace !== e.placeId)
                        continue
                    if (!panel.incompleteOnly || e.outcome === "later")
                        rows.push(e)
                }
                return rows
            }
            readonly property var summary: {
                // Q_INVOKABLE calls do not notify QML on their own.
                if (!panel.journal.entries.length)
                    return {}
                return panel.journal.statistics(panel.filterTrip, panel.filterPlace)
            }
            Choice {
                id: filter
                model: [qsTr("Все рыбалки")].concat(log.trips.map(t => panel.tripTitle(t)))
                currentIndex: log.trips.findIndex(t => t.id === panel.filterTrip) + 1
                onActivated: index => {
                    panel.filterTrip = index ? log.trips[index - 1].id : 0
                    log.limit = 25
                }
            }
            Copy {
                visible: !!log.selected.id
                text: qsTr("Озеро %1 · %2 — %3").arg(log.selected.lake || 0).arg(panel.when(log.selected.startedMs))
                    .arg(log.selected.endedMs ? panel.when(log.selected.endedMs) : qsTr("сейчас"))
            }
            Action {
                visible: !!panel.filterPlace
                text: qsTr("%1 · снять фильтр места").arg(log.place.name || "")
                onClicked: panel.filterPlace = 0
            }
            Stats { values: log.summary }
            Copy {
                text: qsTr("Холостых %1 · сходов %2 · без поклёвки %3\nДругой рыбы %4 · без итога %5")
                    .arg(log.summary.miss || 0).arg(log.summary.lost || 0).arg(log.summary.blank || 0)
                    .arg(log.summary.other || 0).arg(log.summary.later || 0)
            }
            KSwitch {
                width: parent.width
                height: panel.touch
                text: qsTr("Только без итога")
                checked: panel.incompleteOnly
                onToggled: panel.incompleteOnly = checked
            }
            Action {
                visible: panel.journal.entries.length > 0
                text: qsTr("Сохранить все рыбалки в CSV")
                toolTipText: qsTr("Файл содержит координаты всех мест")
                onClicked: {
                    csv.selectedFile = "OpenBaitPilot-Fishing-" + Qt.formatDateTime(new Date(), "yyyyMMdd-HHmmss") + ".csv"
                    csv.open()
                }
            }
            Copy {
                visible: !log.displayed.length
                text: panel.incompleteOnly ? qsTr("Нет завозов с отложенным итогом.") : qsTr("Здесь появятся завозы и докормы.")
            }
            Repeater {
                model: log.displayed.slice(0, log.limit)
                delegate: Box {
                    id: row
                    required property var modelData
                    readonly property var item: modelData
                    readonly property var telemetry: item.telemetry || ({})
                    Stack {
                        Heading {
                            color: row.item.outcome === "later" ? AppPalette.linkIdleText
                                : row.item.outcome === "carp" ? AppPalette.linkOkText : AppPalette.textStrong
                            text: (row.item.species || panel.outcome(row.item.outcome))
                                + (row.item.weightKg ? qsTr(" · %1 кг").arg(row.item.weightKg) : "")
                        }
                        Copy {
                            text: (row.item.rod ? qsTr("Удилище %1 · ").arg(row.item.rod) : "")
                                + panel.slot(row.item) + " · " + row.item.name
                        }
                        Copy {
                            text: panel.when(row.item.startedMs) + (row.item.outcome === "feed" ? ""
                                : " — " + (row.item.endedMs ? panel.when(row.item.endedMs) : qsTr("сейчас")))
                        }
                        Copy {
                            text: qsTr("Озеро %1 · %2 · %3").arg(row.item.lake)
                                .arg(row.item.source === "boat" ? qsTr("с кораблика") : qsTr("вручную")).arg(panel.coords(row.item))
                            font.pixelSize: Tokens.fontMd
                        }
                        Copy {
                            visible: row.item.actualLat != null && row.item.actualLon != null
                            text: qsTr("Сброс по GPS · %1, %2").arg(Number(row.item.actualLat).toFixed(6)).arg(Number(row.item.actualLon).toFixed(6))
                            font.pixelSize: Tokens.fontMd
                        }
                        Copy {
                            visible: !!text
                            text: (row.telemetry.depthM !== undefined ? qsTr("Глубина %1 м   ").arg(Number(row.telemetry.depthM).toFixed(2)) : "")
                                + (row.telemetry.waterC !== undefined ? qsTr("Вода %1 °C").arg(Number(row.telemetry.waterC).toFixed(1)) : "")
                        }
                        Copy { visible: !!text; text: row.item.note || "" }
                        Action {
                            visible: row.item.outcome !== "feed"
                            primary: row.item.outcome === "later"
                            text: row.item.outcome === "active" || primary ? qsTr("Указать итог") : qsTr("Исправить итог")
                            onClicked: panel.openForm("result", row.item)
                        }
                    }
                }
            }
            Action {
                visible: log.displayed.length > log.limit
                text: qsTr("Показать ещё")
                onClicked: log.limit += 25
            }
        }
    }

    Component {
        id: places
        Stack {
            id: catalog
            property int limit: 25
            readonly property var list: panel.journal.places
            KSwitch {
                objectName: "showFishingHistory"
                width: parent.width
                height: panel.touch
                text: qsTr("История на карте")
                checked: panel.sync.historyVisible
                onToggled: panel.sync.historyVisible = checked
            }
            Copy {
                visible: panel.sync.historyVisible
                text: qsTr("Учитываются только завозы с итогом. До 4 уд.-ч — серый. С 4 ч — зелёный при одной поклёвке за 4 ч или чаще, красный при нуле за 8 ч и дольше, иначе жёлтый. Звезда отмечает рыбу от 10 кг.")
            }
            Copy {
                text: qsTr("Номер точки можно использовать повторно. История остаётся у места с его координатами.")
            }
            Copy {
                visible: !catalog.list.length
                text: qsTr("После подключения кораблика здесь появятся сохранённые точки. Для ручного завоза укажите координаты.")
            }
            Repeater {
                model: catalog.list.slice(0, catalog.limit)
                delegate: Box {
                    id: placeBox
                    required property var modelData
                    readonly property var place: modelData
                    Stack {
                        Heading {
                            text: qsTr("М%1 · %2").arg(placeBox.place.id).arg(placeBox.place.name)
                        }
                        Copy {
                            color: AppPalette.textStrong
                            text: qsTr("Озеро %1 · ").arg(placeBox.place.lake)
                                + (placeBox.place.currentSlot
                                    ? (placeBox.place.lake === panel.sync.currentLake
                                        ? qsTr("точка %1").arg(placeBox.place.currentSlot)
                                        : qsTr("в памяти · точка %1").arg(placeBox.place.currentSlot))
                                    : placeBox.place.lastSlot ? qsTr("архив · бывшая точка %1").arg(placeBox.place.lastSlot)
                                    : qsTr("свои координаты"))
                        }
                        Copy { text: panel.coords(placeBox.place) }
                        Copy { text: panel.totals(placeBox.place) }
                        Copy {
                            visible: placeBox.place.maxKg > 0
                            text: qsTr("Самая крупная рыба · %1 кг").arg(placeBox.place.maxKg)
                        }
                        Copy {
                            text: qsTr("С итогом %1 уд.-ч · без итога %2").arg(Number(placeBox.place.confirmedHours).toFixed(1))
                                .arg(placeBox.place.later)
                        }
                        Copy {
                            visible: placeBox.place.confirmedHours >= 4
                            text: qsTr("За 4 уд.-ч · %1 поклёвки")
                                .arg((placeBox.place.bites * 4 / Math.max(4, placeBox.place.confirmedHours)).toFixed(2))
                        }
                        Hint { text: panel.blankWarning(placeBox.place) }
                        Pair {
                            Action {
                                width: parent.half
                                text: qsTr("Журнал")
                                onClicked: panel.history(0, placeBox.place.id)
                            }
                            Action {
                                width: parent.half
                                text: qsTr("Назвать")
                                onClicked: panel.openForm("rename", placeBox.place)
                            }
                        }
                    }
                }
            }
            Action {
                visible: catalog.list.length > catalog.limit
                text: qsTr("Показать ещё")
                onClicked: catalog.limit += 25
            }
        }
    }
    Component {
        id: renameForm
        Stack {
            Copy { text: panel.coords(panel.record) }
            Field {
                id: placeName
                text: panel.record.name || ""
                placeholderText: qsTr("Новое название")
                maximumLength: 80
            }
            Action {
                text: qsTr("Сохранить название")
                enabled: !!placeName.text.trim()
                primary: true
                onClicked: panel.saved(panel.journal.renamePlace(panel.record.id, placeName.text), qsTr("Название обновлено."))
            }
        }
    }
}
