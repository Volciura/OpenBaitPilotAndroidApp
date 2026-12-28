pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import kqml_types 1.0

Column {
    id: finder
    objectName: "carpSpotPanel"
    required property var advisor
    required property var journal
    required property var sync
    signal mapRequested()
    signal deployRequested(var target)
    signal fieldFocused(Item field)
    signal scrollRequested(real y)

    readonly property int touch: Math.max(44, Tokens.controlHLg)
    readonly property bool waiting: advisor.busy || advisor.weatherBusy
    readonly property bool loaded: advisor.hasSurvey && advisor.lake === lake.value
    readonly property bool matchesLake: sync.currentLake < 0 || sync.currentLake === lake.value
    readonly property var rows: loaded ? advisor.rows : []
    readonly property var leaders: rows.filter(p => p.rank > 0 && p.rank <= 3)
    readonly property var others: rows.filter(p => !p.rank)
    readonly property var row: openedId ? rows.find(p => p.id === openedId) || ({}) : ({})
    property string openedId: ""
    property bool editing: false
    property int limit: 10
    property string pending: ""
    property string invalid: ""
    property bool showConditions: true
    property bool showAdvanced: false
    property bool showWeather: false
    property bool showEcho: false
    readonly property var echoInfo: loaded ? (advisor.echoStats || ({})) : ({})
    readonly property var echoNames: [qsTr("Выкл."), qsTr("Глубина"), qsTr("Эхо"), qsTr("Рассеяние"), qsTr("Трава"), qsTr("Грунт")]
    readonly property int layerIndex: loaded ? (advisor.echoLayer || 0) : 0
    property bool showOthers: false
    property real returnY: 0

    readonly property bool geometryChanged: loaded && (radius.number !== advisor.options.radiusM
        || noise.number !== advisor.options.noiseM)
    readonly property bool changedInputs: loaded && (geometryChanged || water.value.trim().replace(",", ".") !== String(advisor.options.waterC ?? "")
        || margin.number !== advisor.options.armErrorM || hour.value !== advisor.options.offsetHours
        || approval.checked !== advisor.options.clearAccess || autoWeather.checked !== !!advisor.options.autoWeather)
    spacing: Tokens.spaceLg

    function decimal(n, digits = 1) {
        return n == null || !isFinite(n) ? "—" : Number(n).toFixed(digits).replace(".", ",")
    }
    function label(p) {
        return p.name || (p.slot ? qsTr("Точка %1").arg(p.slot) : qsTr("Участок %1").arg(p.id))
    }
    function readOptions() {
        const o = advisor.options
        radius.value = String(o.radiusM ?? 2)
        noise.value = String(o.noiseM ?? 0.1)
        margin.value = String(o.armErrorM ?? 1.5)
        hour.value = o.offsetHours || 0
        water.value = String(o.waterC ?? "")
        approval.checked = !!o.clearAccess
        autoWeather.checked = !!o.autoWeather
    }
    function resetLocalConditions() {
        approval.checked = false
        autoWeather.checked = false
        water.value = ""
        hour.value = 0
        showConditions = true
        showOthers = false
        invalid = ""
    }
    function jump(y) {
        Qt.callLater(() => finder.scrollRequested(y))
    }
    function back() {
        if (!openedId)
            return false
        InputMethod.hide()
        invalid = ""
        if (editing) {
            editing = false
            jump(0)
        } else {
            openedId = ""
            jump(returnY)
        }
        return true
    }
    function show(item, edit) {
        invalid = ""
        InputMethod.hide()
        if (!openedId)
            returnY = item.mapToItem(finder, 0, 0).y
        openedId = item.point.id
        editing = edit
        jump(0)
    }
    function calculate(kind) {
        InputMethod.hide()
        invalid = ""
        if (kind === "restore") {
            pending = kind
            advisor.restore(lake.value)
        } else {
            if (!water.valid || !radius.valid || !noise.valid || !margin.valid) {
                showAdvanced = true
                showConditions = true
                invalid = qsTr("Проверьте диапазоны в выделенных полях.")
                jump(0)
                return
            }
            const options = {radiusM: radius.number, noiseM: noise.number, armErrorM: margin.number,
                             waterC: water.value.trim().replace(",", "."), offsetHours: hour.value,
                             clearAccess: approval.checked, autoWeather: autoWeather.checked}
            pending = kind
            if (kind === "analyze")
                advisor.analyze(lake.value, options)
            else
                advisor.recalculate(options)
        }
        Qt.callLater(finder.finished)
    }
    function finished() {
        if (advisor.busy || !pending)
            return
        const action = pending
        pending = ""
        if (advisor.error) {
            jump(0)
            return
        }
        if (action === "annotate") {
            editing = false
            openedId = ""
            jump(0)
            return
        }
        if (loaded) {
            readOptions()
            showConditions = false
            showOthers = !leaders.length
            limit = 10
        }
        jump(0)
    }
    function locate(id) {
        advisor.focus(id)
        mapRequested()
    }
    function deploy(p) {
        const snapshot = advisor.snapshot(p.id)
        if (!snapshot || !Object.keys(snapshot).length) {
            invalid = qsTr("Пересчитайте рейтинг перед записью завоза.")
            jump(0)
            return
        }
        deployRequested({carpSpot: snapshot, name: label(p), lake: advisor.lake, lat: Number(p.lat),
                         lon: Number(p.lon), slot: p.slot || 0})
    }

    Component.onCompleted: {
        lake.value = advisor.hasSurvey ? advisor.lake : sync.currentLake >= 0 ? sync.currentLake
            : journal.session.id ? journal.session.lake : 0
        readOptions()
        showConditions = !loaded
        showOthers = !leaders.length
    }
    Connections {
        target: finder.advisor
        function onChanged() { Qt.callLater(finder.finished) }
    }

    component Stack: Column {
        width: parent ? parent.width : 0
        spacing: Tokens.spaceMd
    }
    component Card: Frame {
        width: parent ? parent.width : 0
        padding: Tokens.spaceLg
        background: Rectangle { radius: Tokens.radiusLg; color: AppPalette.card }
    }
    component Pair: Row {
        width: parent.width
        spacing: Tokens.spaceMd
        readonly property real half: (width - spacing) / 2
    }
    component Copy: Text {
        width: parent ? parent.width : 0
        textFormat: Text.PlainText
        wrapMode: Text.Wrap
        visible: text.length > 0
        color: AppPalette.textSecond
        font.pixelSize: Tokens.fontBase
    }
    component Title: Copy {
        font.bold: true
        color: AppPalette.textStrong
        font.pixelSize: Tokens.fontLg
    }
    component Note: Copy { color: AppPalette.linkIdleText }
    component Action: KButton {
        property bool primary: false
        width: parent ? parent.width : 0
        height: finder.touch
        horizontalPadding: Tokens.spaceSm
        cornerRadius: Tokens.radiusLg
        normalBg: primary ? AppPalette.accentBg : AppPalette.chipRaised
        hoverBg: primary ? AppPalette.accentBgHover : AppPalette.chipRaisedHover
        textColor: primary ? AppPalette.accentText : AppPalette.textStrong
    }
    component Toggle: KSwitch {
        width: parent.width
        height: finder.touch
        fontPixelSize: Tokens.fontBase
    }
    component NumberInput: Stack {
        id: input
        required property string label
        property alias value: field.text
        property alias hint: field.placeholderText
        property real low: 0
        property real high: 1
        property bool optional: false
        readonly property real number: Number(value.trim().replace(",", "."))
        readonly property bool valid: value.trim() ? /^(?:\d+(?:[.,]\d*)?|[.,]\d+)$/.test(value.trim())
            && isFinite(number) && number >= low && number <= high : optional
        spacing: Tokens.spaceXs
        Copy { text: input.label; font.pixelSize: Tokens.fontMd }
        TextField {
            id: field
            objectName: input.objectName + "Input"
            Accessible.name: input.label
            width: parent.width
            height: finder.touch
            font.pixelSize: Tokens.fontLg
            inputMethodHints: Qt.ImhFormattedNumbersOnly
            selectByMouse: true
            color: AppPalette.text
            placeholderTextColor: AppPalette.textSecond
            leftPadding: Tokens.spaceMd
            maximumLength: 18
            placeholderText: "%1…%2".arg(input.low).arg(input.high)
            background: Rectangle {
                radius: Tokens.radiusMd
                color: AppPalette.bg
                border.color: !input.valid && (field.text.length || finder.invalid.length) ? AppPalette.linkDownBorder
                    : field.activeFocus ? AppPalette.accentBorder : AppPalette.border
            }
            onActiveFocusChanged: if (activeFocus) finder.fieldFocused(this)
        }
        Copy {
            text: !input.valid && (field.text.length || finder.invalid.length)
                ? qsTr("От %1 до %2").arg(input.low).arg(input.high) : ""
            color: AppPalette.linkDownText
            font.pixelSize: Tokens.fontMd
        }
    }

    Copy {
        color: AppPalette.linkDownText
        text: finder.invalid || finder.advisor.error
    }
    ProgressBar {
        visible: finder.waiting
        width: parent.width
        indeterminate: true
    }
    Copy {
        text: finder.advisor.busy ? qsTr("Считаем рейтинг участков…")
            : finder.advisor.weatherBusy ? qsTr("Загружаем прогноз…") : ""
    }
    Stack {
        id: overview
        visible: !finder.openedId
        spacing: Tokens.spaceLg
        Copy {
            text: finder.loaded ? "" : qsTr("Выберите озеро и обработайте промер с глубинами и GPS. Сверьте участки с журналом и подтвердите доступ к месту ловли.")
        }
        Card {
            Stack {
                enabled: !finder.waiting
                Pair {
                    Title {
                        text: qsTr("Озеро STM32")
                        width: parent.half
                        height: finder.touch
                        verticalAlignment: Text.AlignVCenter
                    }
                    KSpinBox {
                        id: lake
                        objectName: "carpLake"
                        width: parent.half
                        height: finder.touch
                        editable: false
                        from: 0
                        to: 9
                        onValueModified: finder.resetLocalConditions()
                    }
                }
                Note {
                    text: finder.matchesLake ? ""
                        : qsTr("Кораблик на озере %1. Для карты и записи завоза номера озёр должны совпадать.").arg(finder.sync.currentLake)
                }
                Action {
                    objectName: "restoreCarpSurvey"
                    visible: !finder.loaded
                    text: qsTr("Открыть последний промер")
                    onClicked: finder.calculate("restore")
                }
                Action {
                    objectName: "toggleCarpSettings"
                    visible: finder.loaded
                    text: finder.showConditions ? qsTr("Скрыть условия  −") : qsTr("Условия и погода  +")
                    onClicked: finder.showConditions = !finder.showConditions
                }
                Stack {
                    visible: finder.showConditions
                    Pair {
                        NumberInput {
                            id: water
                            objectName: "carpWater"
                            width: parent.half
                            label: qsTr("Вода, °C")
                            optional: true
                            high: 45
                            hint: qsTr("Авто")
                        }
                        Stack {
                            width: parent.half
                            spacing: Tokens.spaceXs
                            Copy {
                                font.pixelSize: Tokens.fontMd
                                text: hour.value ? qsTr("Через %1 ч").arg(hour.value) : qsTr("Сейчас")
                            }
                            KSpinBox {
                                id: hour
                                objectName: "carpOffset"
                                width: parent.width
                                height: finder.touch
                                from: 0
                                to: 24
                                editable: false
                            }
                        }
                    }
                    Copy {
                        text: hour.value >= 6 ? qsTr("Через 6 ч и позже текущий замер воды уже не влияет на расчёт.")
                            : qsTr("Пустое поле оставляет замер эхолота. Часы задают время ловли от текущего момента.")
                        font.pixelSize: Tokens.fontMd
                    }
                    Toggle {
                        id: approval
                        objectName: "carpClearSector"
                        text: qsTr("Весь сектор проверен")
                    }
                    Copy {
                        text: approval.checked
                            ? qsTr("Вы подтвердили подачу и вываживание в секторе. Запрещённые участки останутся исключены.")
                            : qsTr("Подтвердите доступность отдельных мест после расчёта. Участки с зацепами или активным нерестом исключите.")
                        font.pixelSize: Tokens.fontMd
                    }
                    Action {
                        objectName: "toggleCarpAccuracy"
                        text: finder.showAdvanced ? qsTr("Параметры промера  −") : qsTr("Параметры промера  +")
                        onClicked: finder.showAdvanced = !finder.showAdvanced
                    }
                    Stack {
                        visible: finder.showAdvanced
                        Pair {
                            NumberInput {
                                id: radius
                                objectName: "carpRadius"
                                width: parent.half
                                low: 1
                                high: 50
                                label: qsTr("Радиус, м")
                            }
                            NumberInput {
                                id: noise
                                objectName: "carpNoise"
                                width: parent.half
                                high: 10
                                label: qsTr("Шум, м")
                            }
                        }
                        NumberInput {
                            id: margin
                            objectName: "carpArmError"
                            high: 100
                            label: qsTr("Погрешность карты и сброса, м")
                        }
                        Copy {
                            text: qsTr("Шум — разброс глубины на ровном дне. Если погрешность больше радиуса, повторите промер или увеличьте радиус.")
                            font.pixelSize: Tokens.fontMd
                        }
                    }
                    Action {
                        objectName: "toggleCarpWeather"
                        text: finder.showWeather ? qsTr("Прогноз погоды  −") : qsTr("Прогноз погоды  +")
                        onClicked: finder.showWeather = !finder.showWeather
                    }
                    Stack {
                        visible: finder.showWeather
                        Copy {
                            text: qsTr("Запрос передаёт Open-Meteo координаты центра промера, округлённые до 0,01°. Без сети доступны сохранённые данные.")
                        }
                        Toggle {
                            id: autoWeather
                            objectName: "carpAutoWeather"
                            text: qsTr("Автообновление погоды")
                        }
                        Copy {
                            text: qsTr("После расчёта приложение будет запрашивать и обновлять прогноз для выбранного озера, пока работает на экране.")
                            visible: autoWeather.checked
                            font.pixelSize: Tokens.fontMd
                        }
                        Action {
                            objectName: "fetchCarpWeather"
                            text: qsTr("Запросить прогноз один раз")
                            enabled: finder.loaded && !finder.changedInputs
                            onClicked: finder.advisor.fetchWeather()
                        }
                        Copy {
                            text: !finder.loaded ? qsTr("Сначала обработайте промер.")
                                : finder.changedInputs ? qsTr("Сначала примените новые условия расчётом.") : ""
                        }
                    }
                }
                Note {
                    text: finder.geometryChanged ? qsTr("Для нового радиуса или шума снова обработайте текущие данные эхолота.")
                        : finder.changedInputs ? qsTr("Условия изменены. Ниже пока показан предыдущий расчёт.") : ""
                }
                Action {
                    objectName: "recalculateCarp"
                    visible: finder.loaded
                    primary: true
                    enabled: !finder.geometryChanged
                    text: qsTr("Пересчитать")
                    onClicked: finder.calculate("recalculate")
                }
                Action {
                    objectName: "analyzeCarp"
                    primary: !finder.loaded || finder.geometryChanged
                    visible: !finder.loaded || finder.showConditions || finder.geometryChanged
                    text: qsTr("Обработать текущий промер")
                    onClicked: finder.calculate("analyze")
                }
                Copy {
                    visible: finder.loaded && (finder.showConditions || finder.geometryChanged)
                    text: qsTr("Обработка заменит сохранённый промер. Чтобы сохранить уточнения участков, выберите «Пересчитать».")
                    font.pixelSize: Tokens.fontMd
                }
            }
        }
        Copy { text: finder.loaded ? finder.advisor.status : "" }
        Copy { text: finder.loaded ? finder.advisor.weatherStatus : "" }
        Copy {
            textFormat: Text.RichText
            text: (finder.loaded && finder.advisor.conditions.weatherAgeH != null) || (finder.showWeather && finder.showConditions)
                ? '<a href="https://open-meteo.com/" style="color:' + AppPalette.text
                + '">' + qsTr("Погода от Open-Meteo") + '</a>' : ""
            onLinkActivated: link => Qt.openUrlExternally(link)
            font.pixelSize: Tokens.fontMd
        }
        Stack {
            id: results
            visible: finder.loaded
            spacing: Tokens.spaceLg
            Title { text: finder.leaders.length ? qsTr("Перспективные места") : qsTr("Нужна проверка") }
            Copy { text: finder.advisor.summary }
            Note { text: finder.advisor.advice }
            Stack {
                spacing: Tokens.spaceXs
                Repeater {
                    model: finder.advisor.warnings
                    delegate: Note {
                        required property string modelData
                        text: "• " + modelData
                    }
                }
            }
            Toggle {
                objectName: "carpMapVisible"
                text: qsTr("Участки на карте")
                enabled: finder.matchesLake
                checked: finder.matchesLake && finder.advisor.mapVisible
                onToggled: finder.advisor.mapVisible = checked
            }
            Action {
                objectName: "toggleEchoLayers"
                visible: (finder.echoInfo.cells || 0) > 0
                text: qsTr("Слои промера · %1  %2").arg(finder.echoNames[finder.layerIndex]).arg(finder.showEcho ? "−" : "+")
                onClicked: finder.showEcho = !finder.showEcho
            }
            Card {
                visible: finder.showEcho && (finder.echoInfo.cells || 0) > 0
                Stack {
                    Title { text: qsTr("Эхограмма Kogger") }
                    Copy {
                        text: finder.echoInfo.profiles
                            ? qsTr("Принято профилей %1 из %2\nПовторное эхо в %3 профилях")
                                .arg(finder.echoInfo.valid).arg(finder.echoInfo.profiles).arg(finder.echoInfo.paired)
                            : qsTr("В этом промере доступна только глубина. Нужна полная однолучевая эхограмма с GPS.")
                    }
                    Row {
                        width: parent.width
                        spacing: Tokens.spaceXs
                        EchoButton { index: 0 }
                        EchoButton { index: 1 }
                        EchoButton { index: 2 }
                    }
                    Row {
                        width: parent.width
                        spacing: Tokens.spaceXs
                        EchoButton { index: 3 }
                        EchoButton { index: 4 }
                        EchoButton { index: 5 }
                    }
                    Copy {
                        text: [
                            qsTr("Выберите слой. Пробелы между измерениями оставляем пустыми."),
                            qsTr("От мелких мест к глубоким. Цвета охватывают 10–90-й процентили глубины промера."),
                            qsTr("Сила первого отражения над фоном. Сравнивайте схожие глубины в одном режиме."),
                            qsTr("Доля сигнала в хвосте первого эха. На рассеяние влияют рельеф, камни и трава."),
                            qsTr("Доля профилей с признаками травы. Пропуски означают нехватку наблюдений."),
                            qsTr("От плотного грунта к мягкому. Отметьте проверенные участки в «Уточнить». Нужны оба эталона на близкой глубине в одном режиме.")
                        ][finder.layerIndex]
                    }
                    Copy {
                        visible: finder.layerIndex === 5
                        text: qsTr("Мягких эталонов %1 · плотных %2. Толщина ила неизвестна.")
                            .arg(finder.echoInfo.soft || 0).arg(finder.echoInfo.hard || 0)
                    }
                    Note {
                        text: finder.layerIndex && finder.matchesLake && finder.advisor.mapVisible && !finder.advisor.echoCellCount
                            ? qsTr("Нет данных достаточного качества для этого слоя.") : ""
                    }
                    Action {
                        objectName: "showEchoMap"
                        visible: finder.layerIndex > 0 && finder.advisor.echoCellCount > 0
                        primary: true
                        text: qsTr("На карту · %1 ячеек").arg(finder.advisor.echoCellCount || 0)
                        enabled: !finder.waiting && finder.matchesLake
                        onClicked: {
                            finder.advisor.showEchoMap()
                            finder.mapRequested()
                        }
                    }
                }
            }
            Copy {
                text: qsTr("Баллы задают порядок проверки. По ним нельзя предсказать вероятность поклёвки.")
                font.pixelSize: Tokens.fontMd
            }
            Repeater {
                model: finder.leaders
                delegate: SpotCard {
                    required property var modelData
                    point: modelData
                }
            }
            Action {
                objectName: "toggleCarpOthers"
                visible: finder.others.length > 0
                text: (finder.showOthers ? qsTr("Скрыть остальные") : qsTr("Другие участки"))
                    + " · " + finder.others.length
                onClicked: finder.showOthers = !finder.showOthers
            }
            Repeater {
                model: finder.showOthers ? finder.others.slice(0, finder.limit) : []
                delegate: SpotCard {
                    required property var modelData
                    point: modelData
                }
            }
            Action {
                visible: finder.showOthers && finder.others.length > finder.limit
                text: qsTr("Показать ещё")
                onClicked: finder.limit += 10
            }
            Action {
                enabled: !finder.waiting
                objectName: "hideCarpSurvey"
                text: qsTr("Убрать расчёт с экрана")
                onClicked: {
                    finder.advisor.clear()
                    finder.resetLocalConditions()
                    finder.jump(0)
                }
            }
        }
    }

    component SpotCard: Card {
        id: spot
        required property var point
        readonly property bool leader: point.rank > 0
        Stack {
            Row {
                width: parent.width
                spacing: Tokens.spaceMd
                Rectangle {
                    visible: spot.leader
                    width: visible ? finder.touch : 0
                    height: finder.touch
                    radius: Tokens.radiusLg
                    color: AppPalette.accentBg
                    Text {
                        anchors.centerIn: parent
                        color: AppPalette.accentText
                        font.bold: true
                        font.pixelSize: Tokens.fontXl
                        text: "№" + spot.point.rank
                    }
                }
                Stack {
                    width: parent.width - points.width - (spot.leader ? finder.touch + 2 * parent.spacing : parent.spacing)
                    spacing: Tokens.spaceXxs
                    Title { text: finder.label(spot.point) }
                    Copy {
                        text: (spot.point.depth_m ? qsTr("%1 м").arg(finder.decimal(spot.point.depth_m, 2)) : qsTr("Нет глубины"))
                            + (spot.point.slot ? qsTr("  ·  Точка %1").arg(spot.point.slot) : "")
                            + (spot.point.placeId ? "  ·  М" + spot.point.placeId : "")
                        font.pixelSize: Tokens.fontMd
                    }
                }
                Title {
                    id: points
                    width: implicitWidth
                    height: finder.touch
                    verticalAlignment: Text.AlignVCenter
                    text: finder.decimal(spot.point.finalScore) + " / 100"
                    color: spot.leader ? AppPalette.linkOkText : AppPalette.textSecond
                }
            }
            Copy {
                visible: spot.point.support != null
                text: qsTr("Полнота данных %1% · диапазон %2–%3")
                    .arg(finder.decimal(spot.point.support, 0)).arg(finder.decimal(spot.point.finalLow))
                    .arg(finder.decimal(spot.point.finalHigh))
                font.pixelSize: Tokens.fontMd
            }
            Note { text: spot.point.reason || "" }
            Copy { text: spot.leader ? spot.point.explanation || "" : "" }
            Copy {
                text: spot.point.historyHours ? qsTr("Журнал · %1 уд.-ч · карпов %2 · поклёвок %3")
                    .arg(finder.decimal(spot.point.historyHours)).arg(spot.point.historyCarp).arg(spot.point.historyBites) : ""
                font.pixelSize: Tokens.fontMd
            }
            Pair {
                Action {
                    objectName: "carpDetails_" + spot.point.id
                    width: parent.half
                    text: qsTr("Разбор")
                    primary: spot.leader
                    onClicked: finder.show(spot, false)
                }
                Action {
                    objectName: (spot.leader ? "locateCarp_" : "editCarp_") + spot.point.id
                    width: parent.half
                    text: spot.leader ? qsTr("На карте") : qsTr("Уточнить")
                    enabled: !finder.waiting && (spot.leader ? finder.matchesLake : !finder.changedInputs)
                    onClicked: spot.leader ? finder.locate(spot.point.id) : finder.show(spot, true)
                }
            }
        }
    }

    Loader {
        width: parent.width
        active: !!finder.openedId
        sourceComponent: !finder.row.id ? stalePoint : finder.editing ? editPoint : explainPoint
    }
    Component {
        id: stalePoint
        Stack {
            Note { text: qsTr("Список участков изменился. Вернитесь к результатам и выберите участок заново.") }
            Action { text: qsTr("К результатам"); onClicked: { finder.editing = false; finder.back() } }
        }
    }
    component EchoButton: Action {
        required property int index
        objectName: "echoLayer" + index
        text: finder.echoNames[index]
        width: (parent.width - 2 * Tokens.spaceXs) / 3
        primary: finder.layerIndex === index
        enabled: !finder.waiting && finder.matchesLake
        onClicked: finder.advisor.echoLayer = index
    }

    component Location: Stack {
        Title { text: finder.label(finder.row) }
        Copy {
            text: qsTr("Озеро %1 · %2, %3").arg(finder.advisor.lake)
                .arg(Number(finder.row.lat).toFixed(6)).arg(Number(finder.row.lon).toFixed(6))
                + (finder.row.slot ? qsTr(" · Точка %1").arg(finder.row.slot) : "")
        }
        Note { text: finder.row.reason || "" }
    }
    Component {
        id: explainPoint
        Stack {
            id: facts
            property var point: finder.row
            readonly property bool canLog: point.rank > 0 && !!finder.journal.session.id
                && finder.journal.session.lake === finder.advisor.lake
                && finder.matchesLake
            Location {}
            Copy { text: facts.point.explanation || "" }
            Copy {
                text: [
                    facts.point.annotations?.probeCm != null ? qsTr("Щуп · %1 см").arg(facts.point.annotations.probeCm) : "",
                    facts.point.annotations?.sinkerCm != null ? qsTr("Грузило · %1 см").arg(facts.point.annotations.sinkerCm) : ""
                ].filter(t => t.length).join("   ")
            }
            Card {
                id: signalCard
                readonly property var echo: facts.point.echo || ({})
                visible: !!echo.profiles
                Stack {
                    Title {
                        text: signalCard.echo.frequency
                            ? qsTr("Эхо · %1 кГц").arg(signalCard.echo.frequency) : qsTr("Эхо участка")
                    }
                    Copy {
                        text: signalCard.echo.state === "mixed"
                            ? qsTr("В центре есть разные режимы съёмки. Повторите проход с одними настройками.")
                            : !signalCard.echo.valid ? qsTr("Дно неоднозначно или профиль повреждён.")
                            : qsTr("Принято %1 из %2 · качество %3%")
                                .arg(signalCard.echo.valid).arg(signalCard.echo.profiles)
                                .arg(finder.decimal(100*signalCard.echo.quality,0))
                    }
                    Note {
                        text: signalCard.echo.frequencyDeltaCm != null
                            ? qsTr("Разница пиков 240 и 710 кГц · %1 см по %2 ячейкам. На неё влияет и ширина луча.")
                                .arg(finder.decimal(signalCard.echo.frequencyDeltaCm)).arg(signalCard.echo.pairedCells) : ""
                    }
                    Copy {
                        visible: signalCard.echo.first != null
                        text: qsTr("Первое эхо %1 · повторное %2\nШирина пика %3 см · хвост %4%")
                            .arg(finder.decimal(signalCard.echo.first,0)).arg(finder.decimal(signalCard.echo.second,0))
                            .arg(finder.decimal(signalCard.echo.widthCm))
                            .arg(finder.decimal(100*signalCard.echo.tail,0))
                    }
                    Copy {
                        text: signalCard.echo.lagCm != null
                            ? qsTr("Смещение повтора от двойной дальности %1 см. Это не толщина ила.")
                                .arg(finder.decimal(signalCard.echo.lagCm)) : ""
                        font.pixelSize: Tokens.fontMd
                    }
                    Copy {
                        text: signalCard.echo.cover == null ? "" : qsTr("Вероятная трава · покрытие %1%").arg(finder.decimal(signalCard.echo.cover*100,0))
                            + (signalCard.echo.heightCm != null ? qsTr(" · высота около %1 см").arg(finder.decimal(signalCard.echo.heightCm,0)) : "")
                    }
                    Note {
                        text: signalCard.echo.hardness == null ? "" : qsTr("По эталонам · %1 из 100 по плотности")
                            .arg(finder.decimal(signalCard.echo.hardness*100,0))
                    }
                    Copy {
                        text: facts.point.annotations?.bottomCenter != null || facts.point.annotations?.grassCore != null
                            ? qsTr("В рейтинге приоритет у ручных уточнений.") : qsTr("Сила эха показана в кодах над фоном. Оценки предварительные.")
                        font.pixelSize: Tokens.fontMd
                    }
                }
            }
            Note { text: finder.matchesLake ? "" : qsTr("На кораблике выбрано другое озеро. Карта и запись завоза недоступны.") }
            Pair {
                Action {
                    objectName: "carpFocus"
                    text: qsTr("На карте")
                    primary: true
                    enabled: !finder.waiting && finder.matchesLake
                    width: parent.half
                    onClicked: finder.locate(facts.point.id)
                }
                Action {
                    objectName: "carpEditSelected"
                    text: qsTr("Уточнить")
                    enabled: !finder.waiting && !finder.changedInputs
                    width: parent.half
                    onClicked: {
                        finder.editing = true
                        finder.jump(0)
                    }
                }
            }
            Note { text: finder.changedInputs ? qsTr("Примените новые условия для изменения участка и записи завоза.") : "" }
            Action {
                objectName: "carpLogDeployment"
                visible: facts.canLog
                enabled: !finder.waiting && !finder.changedInputs
                text: qsTr("Записать завоз в журнал")
                onClicked: finder.deploy(facts.point)
            }
            Copy {
                visible: facts.canLog
                text: qsTr("Кораблик останется под вашим управлением. Сохраните запись после фактического завоза.")
                font.pixelSize: Tokens.fontMd
            }
            Card {
                visible: !!facts.point.terms
                Stack {
                    Title {
                        text: qsTr("Расчёт · %1 из 100").arg(finder.decimal(facts.point.score, 2))
                    }
                    Repeater {
                        model: [
                            {key: "relief", label: qsTr("Рельеф"), cap: 30},
                            {key: "bottom", label: qsTr("Грунт"), cap: 20},
                            {key: "vegetation", label: qsTr("Растительность"), cap: 20},
                            {key: "depth", label: qsTr("Глубина"), cap: 20},
                            {key: "climate", label: qsTr("Микроклимат"), cap: 10}
                        ]
                        delegate: Stack {
                            id: factor
                            required property var modelData
                            readonly property var terms: facts.point.terms || ({})
                            readonly property real value: terms[modelData.key] || 0
                            readonly property bool unknown: facts.point.evidence !== undefined
                                && !facts.point.evidence[modelData.key]
                            spacing: Tokens.spaceXs
                            Pair {
                                Copy {
                                    width: parent.width - amount.width - parent.spacing
                                    text: factor.modelData.label
                                    color: AppPalette.textStrong
                                }
                                Copy {
                                    id: amount
                                    width: implicitWidth
                                    text: factor.unknown && factor.modelData.key !== "climate" ? qsTr("Нет данных")
                                        : qsTr("%1 из %2").arg(finder.decimal(factor.value, 2)).arg(factor.modelData.cap)
                                }
                            }
                            Rectangle {
                                width: parent.width
                                height: Math.max(5, Tokens.spaceSm)
                                radius: height / 2
                                color: AppPalette.bg
                                Rectangle {
                                    height: parent.height
                                    radius: parent.radius
                                    width: parent.width * Math.min(1, factor.value / factor.modelData.cap)
                                    color: factor.unknown ? AppPalette.textMuted : AppPalette.accentBg
                                }
                            }
                        }
                    }
                    Copy {
                        text: qsTr("Без местных замеров и ветра микроклимат даёт нейтральные 5 баллов.")
                        visible: !facts.point.evidence || !facts.point.evidence.climate
                        font.pixelSize: Tokens.fontMd
                    }
                }
            }
            Card {
                visible: facts.point.score != null
                Stack {
                    Title { text: qsTr("С учётом журнала · %1").arg(finder.decimal(facts.point.finalScore, 2)) }
                    Copy {
                        text: facts.point.historyHours
                            ? qsTr("Рыбалок %1 · %2 уд.-ч\nПоклёвок %3 · карпов %4\nВес истории %5% · поправка %6 балла")
                                .arg(facts.point.historySessions).arg(finder.decimal(facts.point.historyHours))
                                .arg(facts.point.historyBites).arg(facts.point.historyCarp)
                                .arg(finder.decimal(100 * facts.point.historyWeight))
                                .arg(finder.decimal(facts.point.finalScore - facts.point.score, 2))
                            : qsTr("Для этого места пока нет завершённых завозов с итогом. История не меняет балл.")
                    }
                    Copy {
                        text: qsTr("Полнота %1%. При разных значениях недостающих данных оценка может составить от %2 до %3.")
                            .arg(finder.decimal(facts.point.support)).arg(finder.decimal(facts.point.finalLow))
                            .arg(finder.decimal(facts.point.finalHigh))
                    }
                }
            }
            Action { text: qsTr("К результатам"); onClicked: finder.back() }
        }
    }

    Component {
        id: editPoint
        Stack {
            id: edit
            readonly property var initial: finder.row.annotations || ({})
            property string access: initial.access || "default"
            property string reference: initial.reference || ""
            readonly property var soil: [bottomCenter, bottomLow, bottomHigh, bottomQuality]
            readonly property var grass: [grassCore, grassRing, grassQuality]
            readonly property var bank: [bankBearing, bankDistance, fetchM, bankQuality]
            Component.onCompleted: {
                for (const cell of soil.concat(grass, bank))
                    cell.value = String(initial[cell.objectName] ?? "")
                probe.value = String(initial.probeCm ?? "")
                sinker.value = String(initial.sinkerCm ?? "")
                useBottom.checked = bottomCenter.value.length > 0
                useGrass.checked = grassCore.value.length > 0
                useBank.checked = bankBearing.value.length > 0
            }
            function apply() {
                InputMethod.hide()
                const data = {access: access}
                if (reference) data.reference = reference
                for (const cell of [probe, sinker]) {
                    if (!cell.valid) {
                        finder.invalid = qsTr("Проверьте глубину погружения в сантиметрах.")
                        finder.jump(0)
                        return
                    }
                    if (cell.value.trim()) data[cell.objectName] = cell.value.trim().replace(",", ".")
                }
                const cells = (useBottom.checked ? soil : []).concat(useGrass.checked ? grass : [], useBank.checked ? bank : [])
                for (const cell of cells) {
                    if (!cell.valid) {
                        finder.invalid = qsTr("Заполните все поля выбранной группы или отключите её.")
                        finder.jump(0)
                        return
                    }
                    data[cell.objectName] = cell.value.trim().replace(",", ".")
                }
                if (useBottom.checked && bottomLow.number > bottomHigh.number) {
                    finder.invalid = qsTr("Минимум твёрдости в кольце не может быть выше максимума.")
                    finder.jump(0)
                    return
                }
                finder.invalid = ""
                finder.pending = "annotate"
                finder.advisor.annotate(finder.openedId, data)
                Qt.callLater(finder.finished)
            }

            Location {}
            Card {
                Stack {
                    Title { text: qsTr("Доступность места") }
                    KTabBar {
                        objectName: "carpAccess"
                        width: parent.width
                        buttonHeight: finder.touch
                        fontPixelSize: Tokens.fontMd
                        options: [
                            {label: qsTr("По сектору"), value: "default"},
                            {label: qsTr("Можно"), value: "clear"},
                            {label: qsTr("Запрет"), value: "blocked"}
                        ]
                        currentValue: edit.access
                        onValueSelected: value => edit.access = value
                    }
                    Copy {
                        text: edit.access === "clear" ? qsTr("Вы проверили подачу снасти и вываживание именно здесь. Ограничения качества промера и травы сохраняются.")
                            : edit.access === "blocked" ? qsTr("Исключить участок и соседние места в пределах радиуса даже при общем разрешении.")
                            : qsTr("Использовать допуск сектора. После 8 удочко-часов без поклёвок поблизости нужна отдельная проверка места.")
                    }
                }
            }
            Card {
                visible: !!finder.row.echo?.referenceOk || !!edit.reference
                Stack {
                    Title { text: qsTr("Эталон грунта") }
                    Copy {
                        text: qsTr("Отмечайте только проверенное щупом чистое дно. Эталон действует до новой обработки промера.")
                    }
                    KTabBar {
                        objectName: "echoReference"
                        width: parent.width
                        buttonHeight: finder.touch
                        fontPixelSize: Tokens.fontMd
                        options: [
                            {label: qsTr("Нет"), value: "none"},
                            {label: qsTr("Мягкий"), value: "soft"},
                            {label: qsTr("Плотный"), value: "hard"}
                        ]
                        currentValue: edit.reference || "none"
                        onValueSelected: value => edit.reference = value === "none" ? "" : value
                    }
                }
            }
            Card {
                Stack {
                    Title { text: qsTr("Проверка на воде") }
                    Copy { text: qsTr("Погружение в грунт от его поверхности. Оставьте поля пустыми, если не измеряли.") }
                    Pair {
                        NumberInput { id: probe; objectName: "probeCm"; width: parent.half; label: qsTr("Щуп, см"); high: 1000; optional: true }
                        NumberInput { id: sinker; objectName: "sinkerCm"; width: parent.half; label: qsTr("Грузило, см"); high: 1000; optional: true }
                    }
                    Copy { text: qsTr("Замеры относятся только к этому промеру и хранятся вместе с уточнениями."); font.pixelSize: Tokens.fontMd }
                }
            }
            Copy {
                text: qsTr("Добавляйте только проверенные данные. Для долей и качества введите число от 0 до 1. Например, 0,7 означает 70%.")
            }
            Card {
                Stack {
                    Toggle { id: useBottom; objectName: "useCarpBottom"; text: qsTr("Грунт") }
                    Stack {
                        visible: useBottom.checked
                        Copy { text: qsTr("Твёрдость относительно местных образцов. В кольце вокруг центра используйте 10-й и 90-й процентили.") }
                        Pair {
                            NumberInput { id: bottomCenter; objectName: "bottomCenter"; width: parent.half; label: qsTr("Центр") }
                            NumberInput { id: bottomQuality; objectName: "bottomQuality"; width: parent.half; label: qsTr("Качество") }
                        }
                        Pair {
                            NumberInput { id: bottomLow; objectName: "bottomLow"; width: parent.half; label: qsTr("Кольцо P10") }
                            NumberInput { id: bottomHigh; objectName: "bottomHigh"; width: parent.half; label: qsTr("Кольцо P90") }
                        }
                    }
                }
            }
            Card {
                Stack {
                    Toggle { id: useGrass; objectName: "useCarpGrass"; text: qsTr("Растительность") }
                    Stack {
                        visible: useGrass.checked
                        Copy { text: qsTr("Какую долю площади занимает трава?") }
                        Pair {
                            NumberInput { id: grassCore; objectName: "grassCore"; width: parent.half; label: qsTr("Центр") }
                            NumberInput { id: grassRing; objectName: "grassRing"; width: parent.half; label: qsTr("Кольцо") }
                        }
                        NumberInput { id: grassQuality; objectName: "grassQuality"; label: qsTr("Качество наблюдений") }
                    }
                }
            }
            Card {
                Stack {
                    Toggle { id: useBank; objectName: "useCarpBank"; text: qsTr("Берег и ветер") }
                    Stack {
                        visible: useBank.checked
                        Copy { text: qsTr("Азимут от точки к берегу по часовой стрелке от севера. Разгон — длина открытой воды по пути ветра к точке.") }
                        Pair {
                            NumberInput { id: bankBearing; objectName: "bankBearing"; width: parent.half; high: 360; label: qsTr("Азимут, °") }
                            NumberInput { id: bankDistance; objectName: "bankDistance"; width: parent.half; high: 100000; label: qsTr("До берега, м") }
                        }
                        Pair {
                            NumberInput { id: fetchM; objectName: "fetchM"; width: parent.half; high: 100000; label: qsTr("Разгон, м") }
                            NumberInput { id: bankQuality; objectName: "bankQuality"; width: parent.half; label: qsTr("Качество") }
                        }
                    }
                }
            }
            Action {
                objectName: "saveCarpEdits"
                enabled: !finder.waiting
                text: qsTr("Сохранить и пересчитать")
                primary: true
                onClicked: edit.apply()
            }
            Action { text: qsTr("Отмена"); onClicked: finder.back() }
        }
    }
}
