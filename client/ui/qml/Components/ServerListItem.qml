import QtQuick
import QtQuick.Controls
import QtQuick.Controls.impl
import QtQuick.Layouts

import Style 1.0

import "../Controls2"

RadioItemType {
    id: root

    property bool showWarning: false
    property int onlineStatus: 0

    signal settingsRequested()

    StatusBadgeType {
        visible: root.onlineStatus !== 0
        dot: true
        variant: {
            if (root.onlineStatus === 2) {
                return StatusBadgeType.Success
            }
            if (root.onlineStatus === 3) {
                return StatusBadgeType.Destructive
            }
            return StatusBadgeType.Neutral
        }
        text: {
            if (root.onlineStatus === 2) {
                return qsTr("Online")
            }
            if (root.onlineStatus === 3) {
                return qsTr("Offline")
            }
            return qsTr("Checking...")
        }
    }

    Item {
        Layout.preferredWidth: 48
        Layout.preferredHeight: 48

        visible: root.showWarning

        IconImage {
            anchors.centerIn: parent
            width: 24
            height: 24

            source: "qrc:/images/controls/alert-circle.svg"
            sourceSize: Qt.size(24, 24)
            color: AmneziaStyle.color.statusWarning
        }
    }

    IconButtonType {
        icon.source: "qrc:/images/controls/settings.svg"
        Accessible.name: qsTr("Server settings")

        onClicked: root.settingsRequested()
    }
}
