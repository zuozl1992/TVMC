import QtQuick
import QtQuick.Controls

ApplicationWindow {
    visible: true
    width: 700
    height: 410
    minimumWidth: 620
    minimumHeight: 380
    title: qsTr("TVMC - 配置管理")

    ProfileManager {
        anchors.fill: parent
        anchors.margins: 16
    }
}
