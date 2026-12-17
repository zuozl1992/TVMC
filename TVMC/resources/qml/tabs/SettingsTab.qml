import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import "../IptvComponents"

Item {
    id: settingsTab
    signal checkImportedChannelsRequested()
    property int importedCount: 0

    function importFile(filePath) {
        if (filePath.length === 0) return
        backend.importFilePath = filePath
        const count = backend.runImport(filePath)
        importedCount = count
        importResultDialog.text = count > 1
            ? qsTr("导入成功，共导入 %1 条记录。是否开始检查导入频道？").arg(count)
            : count > 0
                ? qsTr("导入成功，共导入 %1 条记录").arg(count)
                : qsTr("导入失败，请检查文件格式")
        importResultDialog.open()
    }

    FolderDialog {
        id: exportLogsDialog
        title: qsTr("选择日志导出目录")
        onAccepted: {
            const result = backend.exportLogs(filePaths.toLocalFile(selectedFolder))
            logExportResultLabel.text = result.success
                ? qsTr("日志已导出：%1").arg(result.path)
                : qsTr("导出日志失败：%1").arg(result.error)
            logExportResultDialog.open()
        }
    }

    Dialog {
        id: logExportResultDialog
        title: qsTr("导出日志")
        anchors.centerIn: Overlay.overlay
        width: Math.min(settingsTab.width - 24, 440)
        modal: true
        standardButtons: Dialog.Ok
        contentItem: Label {
            id: logExportResultLabel
            wrapMode: Text.Wrap
            font.pixelSize: 12
        }
    }

    //监听配置变更信号，更新输入框
    Connections {
        target: backend
        function onEpgUpdateFinished(error) {
            if (error.length > 0) {
                epgResultLabel.text = qsTr("EPG 更新失败：%1").arg(error)
            } else if (backend.epgUrl.length === 0) {
                epgResultLabel.text = qsTr("已清除 EPG 地址和缓存。请重启软件以停用节目指南。")
            } else {
                epgResultLabel.text = qsTr("EPG 已下载成功。请重启软件以加载新的节目指南。")
            }
            epgResultDialog.open()
        }

        function onConfigChanged() {
            leUrlFirst.text = backend.httpUrl
            leFileUrl.text = backend.fileUrl
            leFCCUrl.text = backend.fccUrl
            cbUseFCC.checked = backend.fccEnabled
            leGroupAddress.text = backend.groupAddress
            leGroupPort.text = backend.groupPort
            cbAddTest.checked = backend.addTestEnabled
            cbRemoveRepeat.checked = backend.mergeChannels
            cbOutAddLogo.checked = backend.addLogoEnabled
            cbOutAddHD.checked = backend.addHdSuffix
        }
    }

    Dialog {
        id: epgResultDialog
        title: qsTr("EPG 更新")
        anchors.centerIn: Overlay.overlay
        width: Math.min(settingsTab.width - 24, 420)
        modal: true
        standardButtons: Dialog.Ok

        contentItem: Label {
            id: epgResultLabel
            wrapMode: Text.Wrap
            font.pixelSize: 12
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 4
        spacing: 6

        ScrollView {
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            contentWidth: availableWidth

            ColumnLayout {
                width: settingsTab.width - 8
                spacing: 6

                GroupBox {
                    Layout.fillWidth: true
                    title: qsTr("软件更新")
                    font.pixelSize: 11

                    RowLayout {
                        width: parent.width
                        spacing: 8
                        Label {
                            text: qsTr("当前版本：%1").arg(updateService.currentVersion)
                            font.pixelSize: 11
                        }
                        Label {
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            text: updateService.statusText
                            textFormat: Text.PlainText
                            elide: Text.ElideRight
                            font.pixelSize: 11
                        }
                        IptvSmallButton {
                            objectName: "checkUpdateButton"
                            text: qsTr("检查更新")
                            enabled: !updateService.busy
                            onClicked: {
                                updateDialog.open()
                                updateService.checkForUpdates()
                            }
                        }
                        IptvSmallButton {
                            text: qsTr("查看更新")
                            visible: updateService.available || updateService.busy
                            onClicked: updateDialog.open()
                        }
                    }
                }

                //服务器配置
                GroupBox {
                    Layout.fillWidth: true
                    title: qsTr("服务器配置")
                    font.pixelSize: 11

                    ColumnLayout {
                        width: parent.width
                        spacing: 6

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 4
                            Label { text: qsTr("单播服务地址"); font.pixelSize: 11; Layout.preferredWidth: 70 }
                            TextField { id: leUrlFirst; Layout.fillWidth: true; font.pixelSize: 11; implicitHeight: 24; topPadding: 2; bottomPadding: 2; leftPadding: 4; rightPadding: 4; onTextChanged: backend.httpUrl = text }
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 4
                            Label { text: qsTr("Logo服务地址"); font.pixelSize: 11; Layout.preferredWidth: 70 }
                            TextField { id: leFileUrl; Layout.fillWidth: true; font.pixelSize: 11; implicitHeight: 24; topPadding: 2; bottomPadding: 2; leftPadding: 4; rightPadding: 4; onTextChanged: backend.fileUrl = text }
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 4
                            Label { text: qsTr("FCC服务地址"); font.pixelSize: 11; Layout.preferredWidth: 70 }
                            TextField { id: leFCCUrl; Layout.fillWidth: true; font.pixelSize: 11; implicitHeight: 24; topPadding: 2; bottomPadding: 2; leftPadding: 4; rightPadding: 4; onTextChanged: backend.fccUrl = text }
                            CheckBox { id: cbUseFCC; text: qsTr("启用FCC"); font.pixelSize: 11; implicitHeight: 22; onCheckedChanged: backend.fccEnabled = checked }
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 4
                            Label { text: qsTr("EPG下载地址"); font.pixelSize: 11; Layout.preferredWidth: 70 }
                            TextField {
                                id: epgUrlField
                                Layout.fillWidth: true
                                font.pixelSize: 11
                                implicitHeight: 24
                                topPadding: 2; bottomPadding: 2; leftPadding: 4; rightPadding: 4
                                text: backend.epgUrl
                                placeholderText: qsTr("留空则停用 EPG")
                                enabled: !backend.epgDownloading
                                onAccepted: {
                                    if (epgSaveButton.enabled)
                                        backend.saveEpgUrl(text)
                                }
                            }
                            IptvSmallButton {
                                id: epgSaveButton
                                text: backend.epgDownloading ? qsTr("正在下载…") : qsTr("保存 EPG")
                                enabled: !backend.epgDownloading
                                         && (epgUrlField.text.trim().length > 0 || backend.epgUrl.length > 0)
                                onClicked: backend.saveEpgUrl(epgUrlField.text)
                            }
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 4
                            Label { text: qsTr("回看模板"); font.pixelSize: 11; Layout.preferredWidth: Math.max(70, implicitWidth) }
                            TextField {
                                objectName: "catchupTemplateField"
                                Layout.fillWidth: true
                                font.pixelSize: 11
                                implicitHeight: 24
                                topPadding: 2; bottomPadding: 2; leftPadding: 4; rightPadding: 4
                                text: backend.catchupTemplate
                                placeholderText: "?playseek=${(b)yyyyMMddHHmmss}-${(e)yyyyMMddHHmmss}"
                                onTextEdited: backend.setCatchupTemplate(text, backend.catchupPathFrom, backend.catchupPathTo)
                            }
                            Label { text: qsTr("路径替换"); font.pixelSize: 11 }
                            TextField {
                                objectName: "catchupPathFromField"
                                Layout.preferredWidth: 74
                                font.pixelSize: 11
                                implicitHeight: 24
                                topPadding: 2; bottomPadding: 2; leftPadding: 4; rightPadding: 4
                                text: backend.catchupPathFrom
                                placeholderText: "/PLTV/"
                                Accessible.name: qsTr("原路径前缀")
                                onTextEdited: backend.setCatchupTemplate(backend.catchupTemplate, text, backend.catchupPathTo)
                            }
                            Label { text: "→"; font.pixelSize: 11 }
                            TextField {
                                objectName: "catchupPathToField"
                                Layout.preferredWidth: 74
                                font.pixelSize: 11
                                implicitHeight: 24
                                topPadding: 2; bottomPadding: 2; leftPadding: 4; rightPadding: 4
                                text: backend.catchupPathTo
                                placeholderText: "/TVOD/"
                                Accessible.name: qsTr("回看路径前缀")
                                onTextEdited: backend.setCatchupTemplate(backend.catchupTemplate, backend.catchupPathFrom, text)
                            }
                        }
                    }
                }

                //生成扫描文件
                GroupBox {
                    Layout.fillWidth: true
                    title: qsTr("生成扫描文件")
                    font.pixelSize: 11

                    RowLayout {
                        width: parent.width
                        spacing: 4
                        Label { text: qsTr("组播地址"); font.pixelSize: 11; Layout.preferredWidth: 70 }
                        TextField { id: leGroupAddress; Layout.fillWidth: true; Layout.preferredWidth: 80; Layout.minimumWidth: 50; font.pixelSize: 11; implicitHeight: 24; topPadding: 2; bottomPadding: 2; leftPadding: 4; rightPadding: 4; onTextChanged: backend.groupAddress = text }
                        Label { text: qsTr("端口"); font.pixelSize: 11 }
                        TextField { id: leGroupPort; Layout.fillWidth: true; Layout.preferredWidth: 80; Layout.minimumWidth: 50; font.pixelSize: 11; implicitHeight: 24; topPadding: 2; bottomPadding: 2; leftPadding: 4; rightPadding: 4; onTextChanged: backend.groupPort = text }
                        CheckBox { id: cbAddTest; text: qsTr("包含测试"); font.pixelSize: 11; implicitHeight: 24; onCheckedChanged: backend.addTestEnabled = checked }
                        IptvSmallButton { text: qsTr("生成扫描文件"); onClicked: saveScanFileDialog.open() }
                    }
                }

                //导出文件（含选项、分组、按钮）
                GroupBox {
                    Layout.fillWidth: true
                    title: qsTr("导出文件")
                    font.pixelSize: 11

                    ColumnLayout {
                        width: parent.width
                        spacing: 4

                        //频道分组选择（自动换行）
                        Flow {
                            Layout.fillWidth: true
                            spacing: 4

                            Repeater {
                                id: groupRepeater
                                model: backend.channelGroupOptions

                                CheckBox {
                                    text: modelData.label
                                    font.pixelSize: 11
                                    implicitHeight: 22
                                    property bool initialized: false

                                    //监听配置变更信号，更新选中状态
                                    Connections {
                                        target: backend
                                        function onConfigChanged() {
                                            if (initialized) {
                                                checked = backend.selectedGroups.indexOf(modelData.value) >= 0
                                            }
                                        }
                                    }

                                    Component.onCompleted: {
                                        checked = backend.selectedGroups.indexOf(modelData.value) >= 0
                                        initialized = true
                                    }

                                    onCheckedChanged: {
                                        if (!initialized) return
                                        var groups = backend.selectedGroups.slice()
                                        var idx = groups.indexOf(modelData.value)
                                        if (checked && idx < 0) {
                                            groups.push(modelData.value)
                                        } else if (!checked && idx >= 0) {
                                            groups.splice(idx, 1)
                                        }
                                        backend.selectedGroups = groups
                                    }
                                }
                            }
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 6

                            Repeater {
                                id: qualityRepeater
                                model: ["8K", "4K", "HD", "SD", "HLG"]

                                CheckBox {
                                    required property string modelData
                                    text: modelData
                                    font.pixelSize: 11
                                    implicitHeight: 22
                                    checked: backend.exportQualities.indexOf(modelData) >= 0
                                    onToggled: {
                                        const qualities = backend.exportQualities.filter(quality => quality !== modelData)
                                        if (checked)
                                            qualities.push(modelData)
                                        backend.exportQualities = qualities
                                    }
                                }
                            }
                            Item { Layout.fillWidth: true }
                        }

                        // 导出选项和按钮。
                        RowLayout {
                            Layout.fillWidth: true
                            Layout.alignment: Qt.AlignVCenter
                            spacing: 6

                            CheckBox { id: cbRemoveRepeat; text: qsTr("合并相同频道"); font.pixelSize: 11; implicitHeight: 22; onCheckedChanged: backend.mergeChannels = checked }
                            CheckBox { id: cbOutAddLogo; text: qsTr("导出Logo"); font.pixelSize: 11; implicitHeight: 22; onCheckedChanged: backend.addLogoEnabled = checked }
                            CheckBox {
                                id: cbOutAddHD
                                text: qsTr("导出清晰度")
                                font.pixelSize: 11
                                implicitHeight: 22
                                onCheckedChanged: backend.addHdSuffix = checked
                            }
                            Item { Layout.fillWidth: true }
                            IptvSmallButton { text: qsTr("导出M3U"); enabled: backend.exportQualities.length > 0; onClicked: saveM3uDialog.open() }
                            IptvSmallButton { text: qsTr("导出TXT"); enabled: backend.exportQualities.length > 0; onClicked: saveTxtDialog.open() }
                            IptvSmallButton { text: qsTr("导出XLS"); onClicked: saveXlsDialog.open() }
                            IptvSmallButton { text: qsTr("导出CSV"); onClicked: saveCsvDialog.open() }
                            IptvSmallButton { id: btnExportLogs; text: qsTr("导出日志"); onClicked: exportLogsDialog.open() }
                        }
                    }
                }

                //导入文件
                GroupBox {
                    Layout.fillWidth: true
                    title: qsTr("导入文件")
                    font.pixelSize: 11

                    RowLayout {
                        width: parent.width
                        spacing: 4

                        Label { id: lbFilePath; Layout.fillWidth: true; text: backend.importFilePath; elide: Text.ElideMiddle; font.pixelSize: 11 }
                        IptvSmallButton { text: qsTr("选择文件"); onClicked: importFileDialog.open() }
                        IptvSmallButton {
                            id: btnImport
                            text: qsTr("导入")
                            onClicked: settingsTab.importFile(backend.importFilePath)
                        }
                    }
                }
            }
        }

        //导入结果对话框
        Dialog {
            id: importResultDialog
            objectName: "importResultDialog"
            title: qsTr("导入结果")
            modal: true
            width: Math.min(settingsTab.width - 24, 440)
            x: (parent.width - width) / 2
            y: (parent.height - height) / 2
            standardButtons: settingsTab.importedCount > 1
                ? Dialog.Yes | Dialog.No : Dialog.Ok
            property alias text: resultLabel.text

            onAccepted: {
                if (settingsTab.importedCount > 1)
                    settingsTab.checkImportedChannelsRequested()
            }

            Label {
                id: resultLabel
                font.pixelSize: 12
                wrapMode: Text.Wrap
            }
        }
    }

    //组件加载完成后初始化值
    Component.onCompleted: {
        leUrlFirst.text = backend.httpUrl
        leFileUrl.text = backend.fileUrl
        leFCCUrl.text = backend.fccUrl
        cbUseFCC.checked = backend.fccEnabled
        leGroupAddress.text = backend.groupAddress
        leGroupPort.text = backend.groupPort
        cbAddTest.checked = backend.addTestEnabled
        cbRemoveRepeat.checked = backend.mergeChannels
        cbOutAddLogo.checked = backend.addLogoEnabled
        cbOutAddHD.checked = backend.addHdSuffix
        //分组复选框通过Repeater生成，需要单独处理绑定
    }
}
