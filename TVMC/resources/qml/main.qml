import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import QtQuick.Dialogs
import "IptvComponents"
import "tabs"
import "dialogs"

ApplicationWindow {
    id: root
    visible: true
    width: 920
    height: 670
    title: qsTr("TVMC - IPTV自动扫描&管理工具 V%1").arg(Qt.application.version)
    Material.theme: Material.Light
    Material.primary: "#1976D2"
    Material.accent: "#FF6F00"

    //确认退出对话框
    Dialog {
        id: confirmExitDialog
        title: qsTr("提示")
        modal: true
        anchors.centerIn: parent
        standardButtons: Dialog.Ok | Dialog.Cancel

        Label {
            text: qsTr("确认退出？")
        }

        onAccepted: {
            root.close()
        }
    }

    //重新配置对话框
    Dialog {
        id: reconfigDialog
        title: qsTr("提示")
        modal: true
        anchors.centerIn: parent
        standardButtons: Dialog.Ok | Dialog.Cancel

        Label {
            text: qsTr("确定要重新配置路径吗？需要重启应用。")
        }

        onAccepted: {
            backend.prepareReconfigure()
            Qt.quit()
        }
    }

    //重置数据库对话框
    Dialog {
        id: resetDbDialog
        title: qsTr("确认")
        modal: true
        anchors.centerIn: parent
        standardButtons: Dialog.Ok | Dialog.Cancel

        Label {
            text: qsTr("确定恢复出厂设置？这将删除所有数据并重置配置！")
        }

        onAccepted: {
            backend.resetDatabase()
            backend.resetConfig()
            scannerBackend.restoreDefaults()
            resetSuccessDialog.open()
        }
    }

    //重置成功对话框
    Dialog {
        id: resetSuccessDialog
        title: qsTr("提示")
        modal: true
        anchors.centerIn: parent
        standardButtons: Dialog.Ok

        Label {
            text: qsTr("修复成功，程序即将退出请重新运行。")
        }

        onAccepted: {
            Qt.quit()
        }
    }

    //警告对话框
    Dialog {
        id: warningDialog
        title: qsTr("警告")
        modal: true
        anchors.centerIn: parent
        standardButtons: Dialog.Ok
        property alias text: warningLabel.text

        Label {
            id: warningLabel
        }
    }

    //信息对话框
    InfoDialog { id: infoDialog }

    Dialog {
        id: aboutDialog
        objectName: "aboutDialog"
        readonly property bool checkingForUpdates: updateService.busy && !updateService.downloading
        title: ""
        modal: true
        x: (parent.width - width) / 2
        y: (parent.height - height) / 2
        standardButtons: Dialog.Ok
        width: 650
        height: 550
        font.pixelSize: 11

        contentItem: ColumnLayout {
            spacing: 12

            Label {
                Layout.fillWidth: true
                text: qsTr("TVMC 频道管理工具")
                font.pixelSize: 20
                font.bold: true
            }

            GridLayout {
                Layout.fillWidth: true
                columns: 2
                columnSpacing: 12
                rowSpacing: 8

                Label { text: qsTr("软件版本"); font.pixelSize: 12 }
                RowLayout {
                    objectName: "softwareVersionRow"
                    Layout.fillWidth: true
                    spacing: 8

                    Text {
                        objectName: "currentVersionLink"
                        text: '<a href="https://gitcode.com/zuozl/TVMC/releases">v%1</a>'.arg(updateService.currentVersion)
                        textFormat: Text.RichText
                        font.pixelSize: 12
                        onLinkActivated: function(link) { Qt.openUrlExternally(link) }
                    }

                    Label {
                        objectName: "latestVersionLabel"
                        visible: updateService.latestVersion.length > 0
                        text: qsTr("最新版本：%1").arg(updateService.latestVersion)
                        font.pixelSize: 12
                    }

                    ProgressBar {
                        objectName: "updateDownloadProgress"
                        Layout.fillWidth: true
                        visible: updateService.downloading
                        value: updateService.progress
                        Accessible.name: qsTr("下载进度：%1%").arg(Math.floor(updateService.progress * 100))
                    }

                    Label {
                        visible: updateService.downloading
                        text: Math.floor(updateService.progress * 100) + "%"
                        font.pixelSize: 12
                    }

                    Label {
                        objectName: "downloadStatusLabel"
                        Layout.fillWidth: true
                        Layout.preferredWidth: 0
                        visible: !updateService.downloading
                        text: updateService.statusIsForDownload ? updateService.statusText : ""
                        textFormat: Text.PlainText
                        wrapMode: Text.Wrap
                        font.pixelSize: 12
                    }

                    IptvSmallButton {
                        objectName: "checkUpdateButton"
                        text: aboutDialog.checkingForUpdates ? updateService.statusText : qsTr("检查更新")
                        enabled: !updateService.busy
                        onClicked: updateService.checkForUpdates()
                    }

                    IptvSmallButton {
                        objectName: "downloadUpdateButton"
                        text: qsTr("下载更新")
                        visible: updateService.available && !updateService.busy && updateService.downloadedFile.length === 0
                        onClicked: updateService.downloadUpdate()
                    }

                    IptvSmallButton {
                        objectName: "cancelUpdateButton"
                        text: qsTr("取消")
                        visible: updateService.busy
                        onClicked: updateService.cancel()
                    }

                    IptvSmallButton {
                        text: qsTr("打开下载目录")
                        visible: updateService.downloadedFile.length > 0
                        onClicked: updateService.openDownloadFolder()
                    }
                }

                Label { text: qsTr("Qt 版本"); font.pixelSize: 12 }
                Label { text: qtVersion; font.pixelSize: 12 }

                Label { text: qsTr("FFmpeg 版本"); font.pixelSize: 12 }
                Label { text: ffmpegVersion; font.pixelSize: 12 }

                Label { text: qsTr("项目地址"); font.pixelSize: 12 }
                Text {
                    text: "<a href=\"https://github.com/zuozl1992/TVMC\">https://github.com/zuozl1992/TVMC</a>"
                    textFormat: Text.RichText
                    font.pixelSize: 12
                    onLinkActivated: function(link) { Qt.openUrlExternally(link) }
                }

                Label { text: qsTr("配置文件路径"); font.pixelSize: 12 }
                Text {
                    Layout.fillWidth: true
                    text: "<a href=\"show-config\">" + configPath.replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;") + "</a>"
                    textFormat: Text.RichText
                    wrapMode: Text.WrapAnywhere
                    font.pixelSize: 12
                    onLinkActivated: function(link) { backend.showFileInFolder(configPath) }
                }

                Label { text: qsTr("数据库文件路径"); font.pixelSize: 12 }
                Text {
                    Layout.fillWidth: true
                    text: "<a href=\"show-db\">" + dbPath.replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;") + "</a>"
                    textFormat: Text.RichText
                    wrapMode: Text.WrapAnywhere
                    font.pixelSize: 12
                    onLinkActivated: function(link) { backend.showFileInFolder(dbPath) }
                }
            }

            Label {
                objectName: "updateStatusLabel"
                Layout.fillWidth: true
                visible: !aboutDialog.checkingForUpdates && !updateService.statusIsForDownload && text.length > 0
                text: updateService.statusText
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                font.pixelSize: 12
            }

            TextArea {
                Layout.fillWidth: true
                visible: updateService.downloadedFile.length > 0
                text: qsTr("下载文件：%1").arg(updateService.downloadedFile)
                textFormat: TextEdit.PlainText
                readOnly: true
                selectByMouse: true
                wrapMode: TextEdit.WrapAnywhere
                font.pixelSize: 12
            }

            ScrollView {
                Layout.fillWidth: true
                Layout.fillHeight: true
                visible: updateService.releaseNotes.length > 0
                contentWidth: availableWidth
                clip: true

                TextArea {
                    text: updateService.releaseNotes
                    textFormat: TextEdit.PlainText
                    readOnly: true
                    selectByMouse: true
                    wrapMode: TextEdit.Wrap
                    font.pixelSize: 12
                }
            }

            Item {
                Layout.fillHeight: true
                visible: updateService.releaseNotes.length === 0
            }
        }
    }

    //文件对话框
    FileDialog {
        id: importFileDialog
        title: qsTr("选择文件")
        nameFilters: [qsTr("所有支持格式(*.mc *.m3u *.txt)"), qsTr("MC文件(*.mc)"), qsTr("M3U文件(*.m3u)"), qsTr("TXT文件(*.txt)")]
        onAccepted: {
            var path = filePaths.toLocalFile(selectedFile)
            backend.importFilePath = path
        }
    }

    //扫描文件生成成功确认对话框
    Dialog {
        id: scanFileConfirmDialog
        title: qsTr("提示")
        modal: true
        x: (parent.width - width) / 2
        y: (parent.height - height) / 2
        standardButtons: Dialog.Yes | Dialog.No

        Label {
            text: qsTr("生成成功，是否自动跳转并填入文件路径？")
        }

        onAccepted: {
            //切换到频道源扫描选项卡
            tabBar.currentIndex = 3
            //设置为文件模式并填入文件路径
            scannerBackend.useUrl = false
            scannerBackend.filePath = scanFileConfirmDialog.filePath
            scanTab.updateUrlField()
        }

        property string filePath: ""
    }

    FileDialog {
        id: saveScanFileDialog
        title: qsTr("保存扫描文件")
        nameFilters: [qsTr("文本文件(*.txt)")]
        fileMode: FileDialog.SaveFile
        onAccepted: {
            var filePath = filePaths.toLocalFile(selectedFile)
            var result = backend.createScanFile(filePath)
            if (result) {
                scanFileConfirmDialog.filePath = filePath
                scanFileConfirmDialog.open()
            } else {
                exportResultDialog.text = qsTr("生成扫描文件失败")
                exportResultDialog.open()
            }
        }
    }

    FileDialog {
        id: saveM3uDialog
        title: qsTr("保存M3U文件")
        nameFilters: [qsTr("m3u(*.m3u)")]
        fileMode: FileDialog.SaveFile
        onAccepted: {
            backend.exportM3u(filePaths.toLocalFile(selectedFile))
            exportResultDialog.text = qsTr("M3U文件已导出")
            exportResultDialog.open()
        }
    }

    FileDialog {
        id: saveTxtDialog
        title: qsTr("保存TXT文件")
        nameFilters: [qsTr("txt(*.txt)")]
        fileMode: FileDialog.SaveFile
        onAccepted: {
            backend.exportTxt(filePaths.toLocalFile(selectedFile))
            exportResultDialog.text = qsTr("TXT文件已导出")
            exportResultDialog.open()
        }
    }

    //导出结果提示对话框
    Dialog {
        id: exportResultDialog
        implicitWidth: 360
        width: Math.min(implicitWidth, root.width - 32)
        title: qsTr("导出结果")
        modal: true
        anchors.centerIn: parent
        standardButtons: Dialog.Ok
        property alias text: exportResultLabel.text

        contentItem: Label {
            id: exportResultLabel
            font.pixelSize: 12
            wrapMode: Text.Wrap
        }
    }

    FileDialog {
        id: saveXlsDialog
        title: qsTr("导出XLS")
        nameFilters: [qsTr("Excel(*.xlsx)")]
        fileMode: FileDialog.SaveFile
        onAccepted: {
            backend.exportExcel(filePaths.toLocalFile(selectedFile))
            exportResultDialog.text = qsTr("XLS文件已导出")
            exportResultDialog.open()
        }
    }

    FileDialog {
        id: saveCsvDialog
        title: qsTr("导出CSV")
        nameFilters: [qsTr("CSV(*.csv)")]
        fileMode: FileDialog.SaveFile
        onAccepted: {
            backend.exportExcel(filePaths.toLocalFile(selectedFile))
            exportResultDialog.text = qsTr("CSV文件已导出")
            exportResultDialog.open()
        }
    }

    //顶部TabBar
    header: TabBar {
        id: tabBar
        Material.background: "#1976D2"
        Material.foreground: "#FFFFFF"

        TabButton {
            text: qsTr("频道编辑")
            font.pixelSize: 14
        }
        TabButton {
            text: qsTr("频道源浏览")
            font.pixelSize: 14
        }
        TabButton {
            text: qsTr("频道源检查")
            font.pixelSize: 14
        }
        TabButton {
            text: qsTr("频道源扫描")
            font.pixelSize: 14
        }
        TabButton {
            id: playbackTabButton
            text: qsTr("频道源播放")
            font.pixelSize: 14
        }
        TabButton {
            text: qsTr("软件配置")
            font.pixelSize: 14
        }
    }

    //Tab内容
    StackLayout {
        id: stackLayout
        currentIndex: tabBar.currentIndex
        anchors.fill: parent
        anchors.margins: currentIndex === playbackTabButton.TabBar.index ? 0 : 8

        EditTab {
            id: editTab
        }

        BrowseTab {
            id: browseTab
            onPlaySourceRequested: function(sourceUrl) {
                tabBar.currentIndex = playbackTabButton.TabBar.index
                playbackTab.playSource(sourceUrl)
            }
        }

        CheckTab {
            id: checkTab
        }

        ScanTab {
            id: scanTab
            onImportRequested: function(filePath) { settingsTab.importFile(filePath) }
        }

        PlaybackTab {
            id: playbackTab
            active: tabBar.currentIndex === playbackTabButton.TabBar.index
        }

        SettingsTab {
            id: settingsTab
            onCheckImportedChannelsRequested: {
                tabBar.currentIndex = 2
                checkTab.startTestCheck()
            }
        }
    }

    //底部工具栏
    footer: ToolBar {
        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 8
            anchors.rightMargin: 8

            IptvProgressBar {
                id: exportProgress
                Layout.fillWidth: true
                Layout.preferredHeight: 20
                value: backend.exportProgress / 100.0
                visible: backend.exporting
                progressColor: "#28a745"
            }

            Item { Layout.fillWidth: true }

            IptvButton {
                text: qsTr("说明")
                style: "secondary"
                Layout.preferredWidth: 120
                onClicked: infoDialog.open()
            }

            IptvButton {
                text: qsTr("配置路径")
                style: "secondary"
                Layout.preferredWidth: 120
                onClicked: reconfigDialog.open()
            }

            IptvButton {
                text: qsTr("修复")
                style: "danger"
                Layout.preferredWidth: 120
                onClicked: resetDbDialog.open()
            }

            ComboBox {
                id: languageCombo
                Layout.preferredWidth: 120
                implicitHeight: 26
                font.pixelSize: 14

                background: Rectangle {
                    radius: 8
                    color: languageCombo.pressed ? "#616161" : (languageCombo.hovered ? "#8a8a8a" : "#757575")
                }

                contentItem: Text {
                    text: languageCombo.displayText
                    font: languageCombo.font
                    color: "#FFFFFF"
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                    leftPadding: 12
                    rightPadding: languageCombo.indicator.width + 8
                }

                indicator: Text {
                    x: languageCombo.width - width - 8
                    y: (languageCombo.height - height) / 2
                    text: "▼"
                    font.pixelSize: 10
                    color: "#FFFFFF"
                }

                model: [
                    { text: "中文", value: "zh_CN" },
                    { text: "English", value: "en_US" }
                ]
                textRole: "text"
                currentIndex: languageManager.currentLanguage === "zh_CN" ? 0 : 1
                onActivated: function(index) {
                    languageManager.switchLanguage(model[index].value)
                }
            }

            IptvButton {
                objectName: "aboutButton"
                text: qsTr("关于")
                style: "secondary"
                Layout.preferredWidth: 120
                Accessible.description: updateService.available ? updateService.statusText : ""
                onClicked: aboutDialog.open()

                Rectangle {
                    objectName: "updateBadge"
                    anchors.top: parent.top
                    anchors.right: parent.right
                    anchors.margins: 5
                    width: 9
                    height: width
                    radius: width / 2
                    color: "#D32F2F"
                    border.color: "white"
                    border.width: 1
                    visible: updateService.available
                }
            }

            Item { Layout.fillWidth: true }
        }
    }

    Component.onCompleted: {
        backend.initialize(configPath, dbPath)
        scannerBackend.initialize()
        scanTab.updateUrlField()
        scanTab.initialized = true
    }
}
