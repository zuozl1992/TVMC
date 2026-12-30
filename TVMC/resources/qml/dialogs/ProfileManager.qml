import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import ".." as Styling

ColumnLayout {
    id: root
    objectName: "profileManager"
    property string selectedId: ""
    property string editingId: ""
    property bool editing: false
    property bool removing: false
    property bool createConfig: false
    property bool createDb: false
    property string errorText: ""
    readonly property var selected: setupHelper.profiles.find(profile => profile.id === selectedId) || null

    component ProfileField: TextField {
        implicitHeight: Styling.Theme.actionHeight
        font.pixelSize: Styling.Theme.fontSizeSmall
        topPadding: 4
        bottomPadding: 4
    }

    function refreshSelection() {
        const profiles = setupHelper.profiles
        if (profiles.some(profile => profile.id === selectedId))
            return
        selectedId = setupHelper.currentId || ""
        if (!profiles.some(profile => profile.id === selectedId))
            selectedId = profiles.length > 0 ? profiles[0].id : ""
    }

    function openEditor(profile) {
        errorText = ""
        editingId = profile ? profile.id : ""
        leName.text = profile ? profile.name : ""
        leConfigPath.text = profile ? profile.configPath : ""
        leDbPath.text = profile ? profile.dbPath : ""
        createConfig = false
        createDb = false
        editing = true
        leName.forceActiveFocus()
    }

    spacing: 10
    Component.onCompleted: {
        refreshSelection()
        if (!selected && !setupHelper.readFailed)
            openEditor(null)
    }
    Connections {
        target: setupHelper
        function onProfilesChanged() { root.refreshSelection() }
    }

    Label {
        Layout.fillWidth: true
        wrapMode: Text.Wrap
        text: setupHelper.readFailed ? qsTr("无法读取配置清单，请检查引导文件。")
              : setupHelper.runningId ? qsTr("每套配置使用各自的配置文件和数据库。启用另一套配置后，软件将重启。")
              : qsTr("请添加一套配置，或修正已有配置的路径，再启用并重启。")
    }

    RowLayout {
        visible: !root.editing
        Layout.fillWidth: true
        Layout.fillHeight: true
        spacing: 12

        ScrollView {
            Layout.preferredWidth: 195
            Layout.preferredHeight: Math.min(profileList.count, 6) * Styling.Theme.actionHeight
            Layout.fillHeight: true
            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
            clip: true
            contentWidth: availableWidth
            ListView {
                id: profileList
                model: setupHelper.profiles
                delegate: ItemDelegate {
                    required property var modelData
                    width: ListView.view.width
                    implicitHeight: Styling.Theme.actionHeight
                    font.pixelSize: Styling.Theme.fontSizeSmall
                    topPadding: 0
                    bottomPadding: 0
                    text: modelData.id === setupHelper.currentId
                          ? qsTr("%1（当前）").arg(modelData.name) : modelData.name
                    highlighted: root.selectedId === modelData.id
                    enabled: !root.removing
                    onClicked: {
                        root.selectedId = modelData.id
                        root.errorText = ""
                    }
                }
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 8

            Label {
                Layout.fillWidth: true
                visible: !!root.selected
                text: qsTr("配置文件:")
            }
            ProfileField {
                Layout.fillWidth: true
                visible: !!root.selected
                readOnly: true
                selectByMouse: true
                text: root.selected ? root.selected.configPath : ""
            }
            Label {
                Layout.fillWidth: true
                visible: !!root.selected
                text: qsTr("数据库文件:")
            }
            ProfileField {
                Layout.fillWidth: true
                visible: !!root.selected
                readOnly: true
                selectByMouse: true
                text: root.selected ? root.selected.dbPath : ""
            }
            Label {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                visible: root.removing || (root.selected && !root.selected.available) || !root.selected
                text: root.removing ? qsTr("移除此配置的登记？配置文件和数据库将保留。")
                      : root.selected ? qsTr("配置文件或数据库文件不存在，请先修正路径。")
                      : qsTr("尚未登记配置。")
            }
            Item { Layout.fillHeight: true }
        }
    }

    GridLayout {
        visible: root.editing
        Layout.fillWidth: true
        columns: 4
        columnSpacing: 8

        Label { text: qsTr("配置名称") }
        ProfileField {
            id: leName
            Layout.fillWidth: true
            Layout.columnSpan: 3
            placeholderText: qsTr("例如：江苏电信")
        }

        Label { text: qsTr("配置文件:") }
        ProfileField {
            id: leConfigPath
            Layout.fillWidth: true
            placeholderText: qsTr("选择或创建配置文件(.ini)")
            onTextEdited: root.createConfig = false
        }
        ToolbarPageButton {
            text: qsTr("选择")
            onClicked: selectConfigDialog.open()
        }
        ToolbarPageButton {
            text: qsTr("新建")
            onClicked: createConfigDialog.open()
        }

        Label { text: qsTr("数据库文件:") }
        ProfileField {
            id: leDbPath
            Layout.fillWidth: true
            placeholderText: qsTr("选择或创建数据库文件(.db)")
            onTextEdited: root.createDb = false
        }
        ToolbarPageButton {
            text: qsTr("选择")
            onClicked: selectDbDialog.open()
        }
        ToolbarPageButton {
            text: qsTr("新建")
            onClicked: createDbDialog.open()
        }
    }

    Item { Layout.fillHeight: true; visible: root.editing }

    Label {
        Layout.fillWidth: true
        visible: root.editing
        wrapMode: Text.Wrap
        text: qsTr("不同配置的配置文件须放在不同文件夹，并各自使用独立的数据库。")
    }
    Label {
        Layout.fillWidth: true
        visible: root.errorText.length > 0
        wrapMode: Text.Wrap
        color: "#c62828"
        text: root.errorText
    }

    RowLayout {
        Layout.fillWidth: true
        visible: !root.editing && !root.removing
        ToolbarPageButton {
            text: qsTr("添加配置")
            enabled: !setupHelper.readFailed
            onClicked: root.openEditor(null)
        }
        ToolbarPageButton {
            text: qsTr("编辑")
            enabled: !!root.selected && !setupHelper.readFailed
            onClicked: root.openEditor(root.selected)
        }
        ToolbarPageButton {
            text: qsTr("移除")
            enabled: !!root.selected && root.selectedId !== setupHelper.runningId && !setupHelper.readFailed
            onClicked: {
                root.errorText = ""
                root.removing = true
            }
        }
        Item { Layout.fillWidth: true }
        ToolbarPageButton {
            id: activateProfileButton
            text: qsTr("启用并重启")
            highlighted: true
            enabled: !!root.selected && root.selected.available && root.selectedId !== setupHelper.runningId
                     && !setupHelper.readFailed
            onClicked: root.errorText = setupHelper.activateProfile(root.selectedId)
        }
    }

    RowLayout {
        Layout.fillWidth: true
        visible: root.editing || root.removing
        Item { Layout.fillWidth: true }
        ToolbarPageButton {
            text: qsTr("取消")
            onClicked: {
                root.editing = false
                root.removing = false
                root.errorText = ""
            }
        }
        ToolbarPageButton {
            id: saveProfileButton
            readonly property bool restarts: setupHelper.pathsRequireRestart(root.editingId, leConfigPath.text, leDbPath.text)
            text: root.removing ? qsTr("确认移除") : restarts ? qsTr("保存并重启") : qsTr("保存")
            highlighted: true
            enabled: root.removing || (leName.text.trim().length > 0 && leConfigPath.text.length > 0 && leDbPath.text.length > 0)
            onClicked: {
                if (root.removing) {
                    root.errorText = setupHelper.removeProfile(root.selectedId)
                    if (!root.errorText)
                        root.removing = false
                    return
                }
                root.errorText = setupHelper.saveProfile(root.editingId, leName.text, leConfigPath.text,
                                                         leDbPath.text, root.createConfig, root.createDb)
                if (!root.errorText) {
                    const profiles = setupHelper.profiles
                    root.selectedId = root.editingId || profiles[profiles.length - 1].id
                    root.editing = false
                }
            }
        }
    }

    FileDialog {
        id: selectConfigDialog
        title: qsTr("选择配置文件")
        nameFilters: [qsTr("INI文件(*.ini)")]
        onAccepted: {
            leConfigPath.text = filePaths.toLocalFile(selectedFile)
            root.createConfig = false
        }
    }
    FileDialog {
        id: createConfigDialog
        title: qsTr("创建配置文件")
        nameFilters: [qsTr("INI文件(*.ini)")]
        defaultSuffix: "ini"
        fileMode: FileDialog.SaveFile
        onAccepted: {
            leConfigPath.text = filePaths.toLocalFile(selectedFile)
            root.createConfig = true
        }
    }
    FileDialog {
        id: selectDbDialog
        title: qsTr("选择数据库文件")
        nameFilters: [qsTr("SQLite数据库(*.db)")]
        onAccepted: {
            leDbPath.text = filePaths.toLocalFile(selectedFile)
            root.createDb = false
        }
    }
    FileDialog {
        id: createDbDialog
        title: qsTr("创建数据库文件")
        nameFilters: [qsTr("SQLite数据库(*.db)")]
        defaultSuffix: "db"
        fileMode: FileDialog.SaveFile
        onAccepted: {
            leDbPath.text = filePaths.toLocalFile(selectedFile)
            root.createDb = true
        }
    }
}
