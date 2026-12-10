import QtQuick
import QtQuick.Controls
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
