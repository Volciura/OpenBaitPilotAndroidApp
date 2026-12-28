import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import kqml_types 1.0
import controls

SettingsGroup {
    id: root
    required property var store
    title: qsTr("Автопилот")
    description: qsTr("OpenBaitPilot · положение и точки кораблика")
    preferredWidth: width
    stateStore: store
    stateKey: "app.autopilot"
    collapsedByDefault: true

    function reload() {
        var p = autopilotBridge.profile
        host.text = p.host
        port.value = p.port
        cruise.value = p.cruisePercent
        arrival.value = p.arrivalRadiusM
        distance.value = p.maxDistanceM
        timeout.value = p.linkTimeoutS
        battery.value = Math.round(p.lowBatteryV * 10)
        returnOnLoss.checked = p.returnOnLoss
    }
    function save() {
        return autopilotBridge.saveProfile({
            host: host.text.trim(), port: port.value,
            cruisePercent: cruise.value, arrivalRadiusM: arrival.value,
            maxDistanceM: distance.value, linkTimeoutS: timeout.value,
            lowBatteryV: battery.value / 10, returnOnLoss: returnOnLoss.checked
        })
    }
    Component.onCompleted: reload()

    component NavigationSwitch: Switch {
        id: control
        Layout.fillWidth: true
        contentItem: Text {
            text: control.text
            font: control.font
            color: control.enabled ? AppPalette.text : AppPalette.textSecond
            wrapMode: Text.WordWrap
            verticalAlignment: Text.AlignVCenter
            leftPadding: control.indicator.width + control.spacing
        }
    }

    ColumnLayout {
        width: parent.width
        spacing: Tokens.spaceMd
        Label {
            Layout.fillWidth: true
            text: qsTr("Этот профиль хранится только на телефоне. Кнопка сохранения пока не передаёт параметры в STM32 и не изменяет управление корабликом.")
            wrapMode: Text.WordWrap
            color: AppPalette.textSecond
        }
        Label { text: qsTr("IPv4 адрес Wi-Fi моста"); color: AppPalette.text }
        TextField {
            id: host
            Layout.fillWidth: true
            inputMethodHints: Qt.ImhNoPredictiveText
            placeholderText: "10.0.0.10"
            Accessible.name: qsTr("IPv4 адрес моста")
        }
        Label { text: qsTr("UDP порт автопилота (сонар: 14444)"); color: AppPalette.text }
        SpinBox { id: port; from: 1; to: 65535; editable: true; Layout.fillWidth: true }
        Label { text: qsTr("Крейсерский газ, %"); color: AppPalette.text }
        SpinBox { id: cruise; from: 0; to: 100; editable: true; Layout.fillWidth: true }
        Label { text: qsTr("Радиус прибытия, м"); color: AppPalette.text }
        SpinBox { id: arrival; from: 1; to: 50; editable: true; Layout.fillWidth: true }
        Label { text: qsTr("Предельное удаление, м"); color: AppPalette.text }
        SpinBox { id: distance; from: 10; to: 5000; editable: true; Layout.fillWidth: true }
        Label { text: qsTr("Тайм-аут связи, с"); color: AppPalette.text }
        SpinBox { id: timeout; from: 1; to: 60; editable: true; Layout.fillWidth: true }
        Label { text: qsTr("Порог батареи: %1 В").arg((battery.value / 10).toFixed(1)); color: AppPalette.text }
        SpinBox { id: battery; from: 50; to: 600; stepSize: 1; Layout.fillWidth: true }
        Switch {
            id: returnOnLoss
            text: qsTr("Возврат при потере связи")
            Layout.fillWidth: true
        }
        Button {
            text: qsTr("Сохранить профиль на телефоне")
            Layout.fillWidth: true
            onClicked: root.save()
        }
        Button {
            text: autopilotBridge.running ? qsTr("Отключить канал автопилота") : qsTr("Подключить канал автопилота")
            Layout.fillWidth: true
            onClicked: {
                if (autopilotBridge.running) autopilotBridge.stop()
                else if (root.save()) autopilotBridge.start()
            }
        }
        Label {
            text: autopilotBridge.status
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
            color: AppPalette.text
        }
        SettingsGroup {
            id: archive
            objectName: "boatLogPanel"
            title: qsTr("Логи автопилота")
            description: qsTr("Black Box и телеметрия с microSD для анализа на ПК")
            Layout.fillWidth: true
            collapsedByDefault: true
            scrollIntoViewOnExpand: false

            readonly property var logs: autopilotBridge.boatLogs
            readonly property var backup: autopilotBridge.sdBackup
            property string backupNotice: ""
            property string notice: ""
            Connections {
                target: archive.backup
                function onChanged() { archive.backupNotice = "" }
            }
            FileDialog {
                id: zip
                title: qsTr("Сохранить архив для ПК")
                fileMode: FileDialog.SaveFile
                nameFilters: [qsTr("Архив ZIP (*.zip)")]
                defaultSuffix: "zip"
                onAccepted: archive.backup.exportZip(selectedFile)
            }
            Connections {
                target: archive.logs
                function onChanged() { archive.notice = "" }
            }
            FileDialog {
                id: csv
                title: qsTr("Сохранить журнал автопилота")
                fileMode: FileDialog.SaveFile
                nameFilters: [qsTr("Журнал CSV (*.csv)")]
                defaultSuffix: "csv"
                onAccepted: archive.logs.exportCsv(selectedFile)
            }
            ColumnLayout {
                width: parent.width
                spacing: Tokens.spaceSm
                Label {
                    text: qsTr("Архив для ПК")
                    color: AppPalette.text
                    font.bold: true
                }
                Label {
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    color: AppPalette.textSecond
                    text: qsTr("После рейса скачайте все журналы BBX и OBP. Оставьте приложение открытым и кораблик включённым. При обрыве повторите выгрузку для докачки.")
                }
                Button {
                    objectName: "downloadSdBackup"
                    Layout.fillWidth: true
                    enabled: archive.backup.active || (autopilotBridge.running && !archive.backup.busy && !archive.logs.busy)
                    text: archive.backup.active ? qsTr("Остановить выгрузку") : qsTr("Скачать все логи для ПК")
                    onClicked: {
                        if (archive.backup.active) archive.backup.cancel()
                        else if (!autopilotBridge.downloadBackup())
                            archive.backupNotice = qsTr("Дождитесь соединения с автопилотом и повторите.")
                    }
                }
                ProgressBar {
                    Layout.fillWidth: true
                    visible: archive.backup.busy
                    indeterminate: visible && archive.backup.progress < 0
                    value: Math.max(0, archive.backup.progress)
                }
                Label {
                    objectName: "sdBackupStatus"
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    color: AppPalette.text
                    text: archive.backupNotice || archive.backup.status
                }
                Button {
                    objectName: "exportSdBackup"
                    Layout.fillWidth: true
                    enabled: archive.backup.available && !archive.backup.busy && !archive.logs.busy
                    text: qsTr("Сохранить ZIP для ПК")
                    onClicked: {
                        zip.selectedFile = "OpenBaitPilot-" + Qt.formatDateTime(new Date(), "yyyyMMdd-HHmmss") + ".zip"
                        zip.open()
                    }
                }
                Label {
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    color: AppPalette.textSecond
                    text: qsTr("ZIP содержит последнюю полную копию, включая координаты и сохранённые точки. Экспорт работает без подключения. Файлы на карте сохраняются.")
                }
                Label {
                    text: qsTr("Телеметрия в CSV")
                    color: AppPalette.text
                    font.bold: true
                }
                Label {
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    color: AppPalette.textSecond
                    text: qsTr("Для таблицы CSV загрузите телеметрию отдельно. Загрузка продолжится с последней проверенной записи.")
                }
                Button {
                    objectName: "downloadBoatLogs"
                    Layout.fillWidth: true
                    enabled: archive.logs.active || (autopilotBridge.running && !archive.logs.busy && !archive.backup.busy)
                    text: archive.logs.active ? qsTr("Остановить загрузку") : qsTr("Загрузить телеметрию для CSV")
                    onClicked: {
                        if (archive.logs.active) archive.logs.cancel()
                        else if (!autopilotBridge.downloadLogs())
                            archive.notice = qsTr("Дождитесь соединения с автопилотом и повторите.")
                    }
                }
                Label {
                    objectName: "boatLogStatus"
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    color: AppPalette.text
                    text: archive.notice || archive.logs.status
                }
                Button {
                    objectName: "exportBoatLogs"
                    Layout.fillWidth: true
                    enabled: archive.logs.available && !archive.logs.busy && !archive.backup.busy
                    text: qsTr("Сохранить CSV")
                    onClicked: csv.open()
                }
                Label {
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    color: AppPalette.textSecond
                    text: qsTr("CSV включает все загруженные записи последней карты. Для экспорта подключение к кораблику не требуется.")
                }
            }
        }
        SettingsGroup {
            id: nav
            objectName: "navigationGroup"
            title: qsTr("Навигация STM32")
            description: qsTr("Настройки действуют до перезапуска кораблика. Автопилот не распознаёт камыши и другие препятствия.")
            Layout.fillWidth: true
            collapsedByDefault: true
            scrollIntoViewOnExpand: false

            readonly property var bridge: autopilotBridge
            readonly property bool connected: bridge.running && bridge.navigationSupported
            readonly property bool busy: bridge.navigationBusy || bridge.homeAnchorBusy
            property bool loaded: false
            property string message: ""
            property var pending: null
            readonly property int mask: loaded ? bridge.navigationProfile.supportedMask : 0
            readonly property var draft: ({
                flags: (alos.checked ? 1 : 0) | (approach.checked ? 2 : 0)
                       | (adaptive.checked ? 4 : 0) | (guard.checked ? 8 : 0),
                anglerKnown: guard.checked,
                latitude: guard.checked ? decimal(latitude.text) : 0,
                longitude: guard.checked ? decimal(longitude.text) : 0,
                marginM: decimal(margin.text)
            })
            readonly property bool valid: draft.marginM >= 0.25 && draft.marginM <= 10
                && Math.abs(draft.latitude) <= 85 && Math.abs(draft.longitude) <= 180
            readonly property bool changed: loaded && !matches(draft, bridge.navigationProfile)
            onDraftChanged: {
                if (loaded && !pending && !busy)
                    message = matches(draft, bridge.navigationProfile)
                        ? qsTr("Значения совпадают с прочитанными.")
                        : qsTr("Изменения ещё не отправлены.")
            }
            onConnectedChanged: {
                if (!connected) {
                    loaded = false
                    message = pending ? qsTr("Результат записи неизвестен. Прочитайте настройки заново.") : ""
                    pending = null
                }
            }

            function decimal(value) {
                const clean = value.trim().replace(",", ".")
                return /^[+-]?(?:\d+\.?\d*|\.\d+)$/.test(clean) ? Number(clean) : NaN
            }
            function matches(a, b) {
                return a.flags === b.flags && a.anglerKnown === b.anglerKnown
                    && Math.abs(a.marginM - b.marginM) <= 0.000001
                    && (!a.anglerKnown || (Math.abs(a.latitude - b.latitude) <= 0.000000051
                                        && Math.abs(a.longitude - b.longitude) <= 0.000000051))
            }
            function receive(p) {
                loaded = false
                alos.checked = !!(p.flags & 1)
                approach.checked = !!(p.flags & 2)
                adaptive.checked = !!(p.flags & 4)
                guard.checked = !!(p.flags & 8)
                latitude.text = p.anglerKnown ? p.latitude.toFixed(7) : ""
                longitude.text = p.anglerKnown ? p.longitude.toFixed(7) : ""
                margin.text = String(Number(p.marginM.toFixed(6)))
                loaded = true
            }

            Connections {
                target: nav.bridge
                function onNavigationCommandFinished(type, result) {
                    if (type !== 9 && type !== 10) return
                    if (result !== 0) {
                        if (type === 9 || result < 0) nav.loaded = false
                        if (type === 9 && result === 8)
                            nav.message = qsTr("Эта прошивка не поддерживает настройки навигации. Обновите STM32.")
                        else if (type === 9 || result < 0)
                            nav.message = qsTr("Нет подтверждения от кораблика. Прочитайте настройки заново.")
                        else if (result === 1)
                            nav.message = qsTr("Кораблик отклонил запись. Проверьте связь с пультом и режим Save.")
                        else
                            nav.message = qsTr("Кораблик отклонил настройки (код %1). Проверьте запас и радиус захода.").arg(result)
                        nav.pending = null
                    } else if (type === 10) {
                        // The bridge issues GET_NAV after SET_NAV. An ACK alone is insufficient.
                        nav.message = qsTr("Проверяем значения на кораблике…")
                    } else {
                        const p = nav.bridge.navigationProfile
                        nav.message = !nav.pending ? qsTr("Настройки прочитаны с кораблика.")
                            : nav.matches(nav.pending, p) ? qsTr("Кораблик подтвердил настройки.")
                            : qsTr("Значения отличаются от отправленных. Показаны настройки кораблика.")
                        nav.pending = null
                        nav.receive(p)
                    }
                }
            }

            ColumnLayout {
                width: parent.width
                spacing: Tokens.spaceSm
                Button {
                    objectName: "readNavigation"
                    Layout.fillWidth: true
                    text: qsTr("Прочитать с кораблика")
                    enabled: nav.bridge.running && !nav.busy && !nav.pending
                    onClicked: nav.message = nav.bridge.requestNavigationProfile()
                        ? qsTr("Читаем настройки…") : qsTr("Канал пока недоступен. Повторите чтение.")
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    visible: nav.connected && nav.loaded
                    enabled: !nav.busy && !nav.pending
                    NavigationSwitch { id: alos; objectName: "navAlos"; text: qsTr("Компенсация сноса (ALOS)"); enabled: !!(nav.mask & 1) }
                    NavigationSwitch { id: approach; objectName: "navApproach"; text: qsTr("Заход по дуге"); enabled: !!(nav.mask & 2) }
                    NavigationSwitch { id: adaptive; objectName: "navAdaptive"; text: qsTr("Адаптивный регулятор руля (PI)"); enabled: !!(nav.mask & 4) }
                    NavigationSwitch { id: guard; objectName: "navGuard"; text: qsTr("Защита лески"); enabled: !!(nav.mask & 8) }
                    Label {
                        visible: guard.checked
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        color: AppPalette.textSecond
                        text: qsTr("Укажите место рыболова в градусах. При риске пересечения лески кораблик остановится. Если рыболов у Home, прямой возврат может быть заблокирован.")
                    }
                    Label { visible: guard.checked; text: qsTr("Широта, °"); color: AppPalette.text }
                    TextField {
                        id: latitude
                        objectName: "anglerLatitude"
                        Layout.fillWidth: true
                        visible: guard.checked
                        inputMethodHints: Qt.ImhFormattedNumbersOnly
                        placeholderText: qsTr("Широта от −85 до 85°")
                        Accessible.name: placeholderText
                    }
                    Label { visible: guard.checked; text: qsTr("Долгота, °"); color: AppPalette.text }
                    TextField {
                        id: longitude
                        objectName: "anglerLongitude"
                        Layout.fillWidth: true
                        visible: guard.checked
                        inputMethodHints: Qt.ImhFormattedNumbersOnly
                        placeholderText: qsTr("Долгота от −180 до 180°")
                        Accessible.name: placeholderText
                    }
                    Label {
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        color: AppPalette.text
                        text: qsTr("Запас на погрешность и снос, м (0,25–10)")
                    }
                    TextField {
                        id: margin
                        objectName: "navigationMargin"
                        Layout.fillWidth: true
                        inputMethodHints: Qt.ImhFormattedNumbersOnly
                        Accessible.name: qsTr("Запас в метрах")
                    }
                    Label {
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        color: AppPalette.textSecond
                        text: !nav.valid ? qsTr("Проверьте диапазоны и заполните все поля.")
                            : qsTr("Для записи включите пульт и переведите SWC в Save.")
                    }
                    Button {
                        objectName: "writeNavigation"
                        Layout.fillWidth: true
                        text: qsTr("Применить на кораблике")
                        enabled: nav.connected && nav.valid && nav.changed && nav.bridge.navigationWritable
                        onClicked: {
                            nav.pending = nav.draft
                            if (nav.bridge.setNavigationProfile(nav.pending)) {
                                nav.message = qsTr("Передаём настройки…")
                            } else {
                                nav.pending = null
                                nav.message = qsTr("Запрос не отправлен. Проверьте связь и режим Save.")
                            }
                        }
                    }
                }
                Label {
                    objectName: "navigationStatus"
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    color: AppPalette.text
                    text: nav.bridge.running ? nav.message : qsTr("Подключите канал автопилота.")
                }
            }
        }
        Label {
            text: qsTr("Возвращение домой")
            font.bold: true
            color: AppPalette.text
        }
        Switch {
            id: homeAnchor
            objectName: "homeAnchorSwitch"
            text: qsTr("Якорь после возвращения домой")
            Layout.fillWidth: true
            enabled: autopilotBridge.homeAnchorWritable
            checked: autopilotBridge.homeAnchorAvailable && autopilotBridge.homeAnchorEnabled
            contentItem: Text {
                text: homeAnchor.text
                font: homeAnchor.font
                color: homeAnchor.enabled ? AppPalette.text : AppPalette.textSecond
                wrapMode: Text.WordWrap
                verticalAlignment: Text.AlignVCenter
                leftPadding: homeAnchor.indicator.width + homeAnchor.spacing
            }
            onClicked: {
                var requested = checked
                checked = Qt.binding(function() {
                    return autopilotBridge.homeAnchorAvailable && autopilotBridge.homeAnchorEnabled
                })
                autopilotBridge.setHomeAnchorEnabled(requested)
            }
        }
        Label {
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
            text: qsTr("Выключено: после прибытия домой газ остаётся в нейтрали до новой команды. Включено: кораблик удерживает Home и может включать мотор, в том числе без связи с пультом. Для изменения переведите SWC в Save; дождитесь сообщения о сохранении в кораблике.")
            color: AppPalette.textSecond
        }
        Label {
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
            text: autopilotBridge.homeAnchorStatus
            color: AppPalette.text
        }
        Label {
            text: qsTr("Получено: %1 байт").arg(autopilotBridge.receivedBytes)
            color: AppPalette.textSecond
        }
        Label {
            text: qsTr("Здесь подключаются положение кораблика и сохранённые точки одновременно. Второе соединение на порт 14445 не требуется. Подключитесь к Wi-Fi OpenBaitPilot. Сонар добавляется отдельно в разделе подключения: UDP, 10.0.0.10, порт назначения 14444, локальный порт 0. После смены Wi-Fi переподключите каналы.")
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
            color: AppPalette.textSecond
        }
    }
}
