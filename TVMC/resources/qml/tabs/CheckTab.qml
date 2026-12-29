import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Controls.Material
import "../IptvComponents"

Item {
    id: checkTab

    readonly property int checkFieldFontSize: 11
    readonly property int checkFieldLeftPadding: 8

    component CheckInput: TextField {
        width: parent.width
        font.pixelSize: checkTab.checkFieldFontSize
        implicitHeight: 28
        topPadding: 2
        bottomPadding: 2
        leftPadding: checkTab.checkFieldLeftPadding
        rightPadding: checkTab.checkFieldLeftPadding
    }

    component CheckCombo: ComboBox {
        id: checkCombo
        width: parent.width
        font.pixelSize: checkTab.checkFieldFontSize
        implicitHeight: 28
        leftPadding: checkTab.checkFieldLeftPadding
        contentItem: Text {
            text: checkCombo.displayText
            font: checkCombo.font
            color: checkCombo.enabled ? checkCombo.Material.foreground : checkCombo.Material.hintTextColor
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
        }
    }

    function switchCheck(action, askToSave) {
        if (askToSave) {
            confirmNextDialog.pendingAction = action
            confirmNextDialog.open()
        } else {
            action()
        }
    }

    component SourceSwitch: Switch {
        id: smallSwitch
        font.pixelSize: 11
        implicitHeight: 16
        leftPadding: 0
        rightPadding: 0
        spacing: 2
        indicator: Item {
            implicitWidth: 18
            implicitHeight: 10
            x: smallSwitch.leftPadding
            y: (smallSwitch.height - height) / 2

            Rectangle {
                anchors.centerIn: parent
                width: 18
                height: 7
                radius: height / 2
                color: smallSwitch.checked ? "#7986CB" : "#BDBDBD"
            }

            Rectangle {
                width: 10
                height: 10
                radius: width / 2
                y: (parent.height - height) / 2
                x: smallSwitch.checked ? parent.width - width : 0
                color: smallSwitch.checked ? "#3F51B5" : "#F5F5F5"
                border.color: smallSwitch.checked ? "#3F51B5" : "#9E9E9E"
                border.width: 1
            }
        }
        enabled: backend.checkTotal > 0 && !backend.checking
    }

    function startTestCheck() {
        rbTest.checked = true
        btnStartCheck.clicked()
    }

    ToolTip {
        id: epgReminder
        parent: checkTab
        x: (parent.width - width) / 2
        y: parent.height - height - 12
        width: Math.min(parent.width - 24, 520)
        modal: false
        focus: false
        timeout: 8000
        font.pixelSize: 12
        text: qsTr("尚未配置 EPG 地址，建议在编辑频道前到“软件配置 → 服务器配置”中填写，以自动匹配频道 ID。")
    }

    //警告对话框
    Dialog {
        id: warningDialog
        title: qsTr("警告")
        modal: true
        x: (parent.width - width) / 2
        y: (parent.height - height) / 2
        standardButtons: Dialog.Ok
        property alias text: warningLabel.text

        Label {
            id: warningLabel
            font.pixelSize: 12
        }
    }

    //监听检测失败信号
    Connections {
        target: backend
        function onStreamCheckFailed(error) {
            warningDialog.text = qsTr("检测失败：%1").arg(error)
            warningDialog.open()
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 4
        spacing: 4

        //启动检查按钮 + 频道下拉列表
        RowLayout {
            Layout.fillWidth: true
            spacing: 8

            IptvSmallButton {
                id: btnStartCheck
                text: qsTr("启动检查")
                enabled: !backend.checking
                onClicked: {
                    if (backend.epgUrl.trim().length === 0)
                        epgReminder.open()
                    else
                        epgReminder.close()
                    checkTab.switchCheck(function() {
                        backend.startCheck(rbNormal.checked, rbOrderByIP.checked)
                    }, backend.checkFccChangedFromSaved)
                }
            }

            //检测地址下拉框
            ComboBox {
                id: cbCheckAddress
                Layout.fillWidth: true
                implicitHeight: 26
                font.pixelSize: 11
                model: backend.checkListModel
                textRole: "fullText"
                currentIndex: backend.checkIndex
                enabled: !backend.checking

                onActivated: function(index) {
                    if (index === backend.checkIndex) return
                    if (backend.checkFccChangedFromSaved)
                        currentIndex = Qt.binding(function() { return backend.checkIndex })
                    checkTab.switchCheck(function() {
                        backend.checkIndex = index
                        backend.recheck()
                    }, backend.checkFccChangedFromSaved)
                }

                delegate: ItemDelegate {
                    width: cbCheckAddress.width
                    height: 28
                    highlighted: cbCheckAddress.currentIndex === index

                    contentItem: RowLayout {
                        spacing: 4
                        Text {
                            text: model.bracket || ""
                            font.bold: true
                            font.pixelSize: 11
                            color: highlighted ? "#FFFFFF" : "#1565C0"
                        }
                        Text {
                            text: model.name || ""
                            font.bold: true
                            font.pixelSize: 11
                            color: highlighted ? "#FFFFFF" : "#212121"
                        }
                        Text {
                            Layout.fillWidth: true
                            text: " | " + model.sourceDetails + " | " + model.ipPort
                            elide: Text.ElideRight
                            font.pixelSize: 11
                            color: highlighted ? "#FFFFFF" : "#757575"
                        }
                    }

                    background: Rectangle {
                        color: highlighted ? "#1976D2" : "transparent"
                    }
                }
            }
        }

        //检测模式、排序方式、台标和检测地址
        RowLayout {
            id: checkHeader
            readonly property real rowHeight: Math.max(56, checkOptions.implicitHeight)
            Layout.fillWidth: true
            Layout.fillHeight: false
            Layout.preferredHeight: rowHeight
            Layout.maximumHeight: rowHeight
            spacing: 8

            ColumnLayout {
                id: checkOptions
                Layout.alignment: Qt.AlignVCenter
                spacing: 4

                //检测模式
                RowLayout {
                    spacing: 8

                    Label { text: qsTr("检测模式:"); font.pixelSize: 11 }
                    ButtonGroup { id: checkTypeGroup }
                    RadioButton {
                        id: rbNormal
                        text: qsTr("正式频道")
                        font.pixelSize: 11
                        implicitHeight: 22
                        checked: true
                        ButtonGroup.group: checkTypeGroup
                    }
                    RadioButton {
                        id: rbTest
                        text: qsTr("测试频道")
                        font.pixelSize: 11
                        implicitHeight: 22
                        ButtonGroup.group: checkTypeGroup
                    }
                }

                //排序方式
                RowLayout {
                    spacing: 8

                    Label { text: qsTr("排序方式:"); font.pixelSize: 11 }
                    ButtonGroup { id: sortOrderGroup }
                    RadioButton {
                        id: rbOrderByIP
                        text: qsTr("按IP排序")
                        font.pixelSize: 11
                        implicitHeight: 22
                        checked: true
                        ButtonGroup.group: sortOrderGroup
                    }
                    RadioButton {
                        id: rbOrderById
                        text: qsTr("按ID排序")
                        font.pixelSize: 11
                        implicitHeight: 22
                        ButtonGroup.group: sortOrderGroup
                    }
                }
            }

            Rectangle {
                Layout.preferredWidth: checkHeader.rowHeight * 9 / 4
                Layout.fillHeight: true
                color: "#F5F5F5"
                border.color: "#E0E0E0"
                border.width: 1

                Image {
                    id: lbLogo
                    anchors.fill: parent
                    anchors.margins: 4
                    fillMode: Image.PreserveAspectFit
                    source: "image://logo/"
                    cache: false

                    Connections {
                        target: backend
                        function onLogoPixmapChanged() {
                            lbLogo.source = ""
                            lbLogo.source = "image://logo/" + Date.now()
                        }
                    }
                }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.minimumWidth: 0
                color: "#FFFFFF"
                border.color: "#BDBDBD"
                border.width: 1
                radius: 2

                Flickable {
                    id: checkAddressScroll
                    anchors.fill: parent
                    anchors.margins: 4
                    clip: true
                    contentWidth: width
                    contentHeight: lbCheckAddress.contentHeight
                    flickableDirection: Flickable.VerticalFlick
                    boundsBehavior: Flickable.StopAtBounds
                    acceptedButtons: Qt.NoButton

                    ScrollBar.vertical: ScrollBar { id: checkAddressBar }

                    TextEdit {
                        id: lbCheckAddress
                        width: Math.max(0, checkAddressScroll.width - checkAddressBar.width)
                        readOnly: true
                        text: backend.checkUrl
                        font.pixelSize: 10
                        wrapMode: TextEdit.WrapAnywhere
                        selectByMouse: true
                        onTextChanged: checkAddressScroll.contentY = 0
                    }
                }
            }
        }

        //检测内容区（视频预览 + 信息）
        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true

            Row {
                anchors.fill: parent
                spacing: 8

                //左侧：频道预览（占4/5宽度）
                Rectangle {
                    width: (parent.width - 8) * 0.8
                    height: width * 9 / 16
                    color: "#000000"
                    border.color: "#E0E0E0"
                    border.width: 1

                    Image {
                        id: framePreview
                        anchors.fill: parent
                        anchors.margins: 2
                        fillMode: Image.PreserveAspectFit
                        source: ""
                        cache: false
                        visible: status === Image.Ready

                        //当framePixmapChanged信号触发时刷新图像
                        Connections {
                            target: backend
                            function onFramePixmapChanged() {
                                framePreview.source = ""
                                if (backend.hasCheckFrame)
                                    framePreview.source = "image://frame/" + Date.now()
                            }
                        }
                    }

                    Label {
                        anchors.left: parent.left
                        anchors.top: parent.top
                        anchors.margins: 8
                        visible: text.length > 0
                        text: backend.catchupPreviewPeriod
                        color: "white"
                        font.pixelSize: 11
                        padding: 4
                        background: Rectangle { color: "#B0000000"; radius: 2 }
                    }

                    Label {
                        anchors.centerIn: parent
                        text: qsTr("频道预览")
                        color: "#666666"
                        font.pixelSize: 12
                        visible: !framePreview.visible
                    }
                }

                //右侧：检测信息（占1/5宽度，单列排列）
                ScrollView {
                    id: checkFieldsScroll
                    objectName: "checkFieldsScroll"
                    width: (parent.width - 8) * 0.2
                    height: parent.height
                    contentWidth: availableWidth
                    clip: true
                    ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

                    Column {
                        width: checkFieldsScroll.availableWidth
                        spacing: 8

                        RowLayout {
                            width: parent.width
                            spacing: 4
                            SourceSwitch {
                                objectName: "checkCatchupSwitch"
                                text: qsTr("回看")
                                checked: backend.checkCatchupEnabled
                                onToggled: backend.checkCatchupEnabled = checked
                            }
                            SourceSwitch {
                                id: swCheckConverted
                                objectName: "checkConvertedSwitch"
                                text: qsTr("代理转换")
                                checked: backend.checkSourceUrlConverted
                                Material.foreground: backend.checkSourceUrlConverted !== backend.dbSourceUrlConverted
                                                     ? "#D32F2F" : Material.primaryTextColor
                                onToggled: backend.checkSourceUrlConverted = checked
                            }
                            Item { Layout.fillWidth: true }
                        }

                        CheckInput {
                            id: leCheckFcc
                            objectName: "checkFccField"
                            enabled: backend.checkTotal > 0 && !backend.checking && backend.checkSourceUrlConverted
                            text: backend.checkFcc
                            placeholderText: qsTr("FCC")
                            color: backend.checkFccChangedFromSaved ? "#D32F2F" : Material.primaryTextColor
                            onTextEdited: backend.checkFcc = text

                            ToolTip.visible: enabled && backend.fccEnabled && unifiedFccHover.hovered
                            ToolTip.text: backend.fccUrl.trim().length > 0
                                          ? qsTr("当前使用统一 FCC：%1").arg(backend.fccUrl.trim())
                                          : qsTr("统一 FCC 地址为空，本次不使用 FCC。")
                            HoverHandler { id: unifiedFccHover }
                        }

                        CheckInput {
                            id: leCheckName
                            text: backend.checkName
                            placeholderText: qsTr("名称")
                            onTextEdited: {
                                backend.checkName = text
                                nameMatches.refresh(text)
                            }
                            onActiveFocusChanged: {
                                if (!activeFocus) nameMatches.close()
                            }
                            Keys.onDownPressed: event => {
                                event.accepted = !inputMethodComposing && nameMatches.moveSelection(1)
                            }
                            Keys.onUpPressed: event => {
                                event.accepted = !inputMethodComposing && nameMatches.moveSelection(-1)
                            }
                            Keys.onReturnPressed: event => {
                                event.accepted = !inputMethodComposing && nameMatches.choose(nameChoices.currentIndex)
                            }
                            Keys.onEnterPressed: event => {
                                event.accepted = !inputMethodComposing && nameMatches.choose(nameChoices.currentIndex)
                            }
                            Keys.onEscapePressed: event => {
                                event.accepted = !inputMethodComposing && nameMatches.visible
                                if (event.accepted) nameMatches.close()
                            }
                        }

                        CheckInput {
                            id: leCheckNotes
                            text: backend.checkNotes
                            placeholderText: qsTr("备注")
                            onTextEdited: backend.checkNotes = text
                        }

                        CheckCombo {
                            id: cbCheckSourceType
                            model: ["TS", "SD", "HD", "4K", "8K"]
                            currentIndex: backend.checkSourceType
                            displayText: backend.checkIndex < 0 || currentText.length === 0
                                         ? qsTr("类型") : qsTr("类型：%1").arg(currentText)
                            onActivated: function(index) { backend.checkSourceType = index }
                        }

                        CheckCombo {
                            id: cbCheckHlg
                            model: [qsTr("Unknown"), qsTr("No"), qsTr("Yes")]
                            currentIndex: backend.checkHlg + 1
                            displayText: backend.checkIndex < 0 || currentText.length === 0
                                         ? qsTr("HLG") : qsTr("HLG：%1").arg(currentText)
                            Material.foreground: backend.checkHlg !== backend.dbHlg
                                                 ? "#D32F2F" : Material.primaryTextColor
                            onActivated: function(index) { backend.checkHlg = index - 1 }
                        }

                        //宽、高、帧率同行显示，值与数据库不同时标红。
                        Row {
                            x: checkTab.checkFieldLeftPadding
                            spacing: 6
                            Row {
                                spacing: 2
                                Label { text: qsTr("宽:"); font.pixelSize: checkTab.checkFieldFontSize }
                                Label {
                                    id: lbCheckWidth
                                    text: backend.checkWidth > 0 ? backend.checkWidth : ""
                                    font.bold: true; font.pixelSize: checkTab.checkFieldFontSize
                                    color: backend.valuesChanged && backend.checkWidth !== backend.dbWidth ? "#D32F2F" : "#212121"
                                }
                            }

                            Row {
                                spacing: 2
                                Label { text: qsTr("高:"); font.pixelSize: checkTab.checkFieldFontSize }
                                Label {
                                    id: lbCheckHeight
                                    text: backend.checkHeight > 0 ? backend.checkHeight : ""
                                    font.bold: true; font.pixelSize: checkTab.checkFieldFontSize
                                    color: backend.valuesChanged && backend.checkHeight !== backend.dbHeight ? "#D32F2F" : "#212121"
                                }
                            }

                            Row {
                                spacing: 2
                                Label { text: qsTr("帧率:"); font.pixelSize: checkTab.checkFieldFontSize }
                                Label {
                                    id: lbCheckFps
                                    text: backend.checkFps > 0 ? backend.checkFps : ""
                                    font.bold: true; font.pixelSize: checkTab.checkFieldFontSize
                                    color: backend.valuesChanged && backend.checkFps !== backend.dbFps ? "#D32F2F" : "#212121"
                                }
                            }
                        }
                    }
                }
            }
        }

        //检测进度条
        RowLayout {
            objectName: "checkProgressRow"
            Layout.fillWidth: true
            spacing: 4
            Label { text: qsTr("进度:"); font.pixelSize: 11 }
            Label {
                id: lbCheckCount
                text: (backend.checkIndex + 1) + " / " + backend.checkTotal
                font.bold: true
                font.pixelSize: 11
            }
            IptvProgressBar {
                Layout.fillWidth: true
                implicitHeight: 16
                value: backend.checkProgress / 100.0
            }
        }

        //操作按钮区
        RowLayout {
            Layout.fillWidth: true
            spacing: 4

            IptvSmallButton {
                text: qsTr("上一个")
                enabled: !backend.checking && backend.checkIndex > 0
                onClicked: checkTab.switchCheck(function() { backend.prevCheck() }, backend.checkFccChangedFromSaved)
            }
            IptvSmallButton {
                objectName: "nextCheckButton"
                text: qsTr("下一个")
                enabled: !backend.checking && backend.checkIndex < backend.checkTotal - 1
                onClicked: checkTab.switchCheck(function() { backend.nextCheck() }, backend.valuesChanged)
            }
            IptvSmallButton { text: qsTr("重试"); onClicked: backend.recheck() }
            IptvSmallButton {
                objectName: "checkCatchupButton"
                text: qsTr("回看")
                enabled: backend.checkCatchupEnabled && backend.catchupTemplate.trim().length > 0 && !backend.checking
                onClicked: backend.checkCatchup()
            }
            IptvSmallButton { text: qsTr("删除"); style: "danger"; onClicked: { confirmRemoveDialog.open() } }
            IptvSmallButton {
                text: qsTr("修改")
                enabled: !backend.checking
                onClicked: {
                    //验证分辨率与类型是否匹配
                    var error = backend.validateSourceType(backend.checkSourceType, backend.checkWidth, backend.checkHeight)
                    if (error.length > 0) {
                        warningDialog.text = error
                        warningDialog.open()
                        return
                    }

                    //检查频道是否存在
                    if (!backend.channelExists(backend.checkName)) {
                        confirmCreateDialog.open()
                    } else {
                        doSubmit()
                    }
                }
            }
            Item { Layout.fillWidth: true }
        }
    }

    Popup {
        id: nameMatches
        parent: leCheckName
        y: leCheckName.height
        width: leCheckName.width
        height: Math.min(6, candidates.length) * rowHeight + 2 * padding
        margins: 4
        padding: 2
        focus: false
        closePolicy: Popup.CloseOnPressOutsideParent
        readonly property int rowHeight: 26
        property var candidates: []

        function refresh(text) {
            candidates = leCheckName.activeFocus && backend.checkIndex >= 0
                         ? backend.matchChannelNames(text) : []
            nameChoices.currentIndex = -1
            nameChoices.positionViewAtBeginning()
            if (candidates.length > 0 && !(candidates.length === 1 && candidates[0] === text))
                open()
            else
                close()
        }

        function moveSelection(step) {
            if (!visible || candidates.length === 0) return false
            const index = nameChoices.currentIndex
            nameChoices.currentIndex = index < 0 ? (step > 0 ? 0 : candidates.length - 1)
                                                : Math.max(0, Math.min(candidates.length - 1, index + step))
            nameChoices.positionViewAtIndex(nameChoices.currentIndex, ListView.Contain)
            return true
        }

        function choose(index) {
            if (!visible || index < 0 || index >= candidates.length) return false
            backend.checkName = candidates[index]
            close()
            leCheckName.cursorPosition = leCheckName.length
            return true
        }

        contentItem: ListView {
            id: nameChoices
            clip: true
            model: nameMatches.candidates
            keyNavigationEnabled: false
            delegate: ItemDelegate {
                required property int index
                required property string modelData
                width: ListView.view.width
                height: nameMatches.rowHeight
                leftPadding: Math.max(0, checkTab.checkFieldLeftPadding - nameMatches.padding)
                font.pixelSize: checkTab.checkFieldFontSize
                focusPolicy: Qt.NoFocus
                text: modelData
                highlighted: index === nameChoices.currentIndex
                onClicked: nameMatches.choose(index)
            }
            ScrollBar.vertical: ScrollBar {}
        }

        Connections {
            target: backend
            function onCheckIndexChanged() { nameMatches.close() }
        }
    }

    //删除确认对话框
    Dialog {
        id: confirmRemoveDialog
        title: qsTr("确认")
        modal: true
        x: (parent.width - width) / 2
        y: (parent.height - height) / 2
        font.pixelSize: 11
        standardButtons: Dialog.Ok | Dialog.Cancel

        Label {
            text: qsTr("确定删除该源？")
            font.pixelSize: 11
        }

        onAccepted: {
            backend.removeCheck()
        }
    }

    //创建新频道确认对话框
    Dialog {
        id: confirmCreateDialog
        implicitWidth: 420
        width: Math.min(implicitWidth, checkTab.width - 32)
        title: qsTr("确认创建")
        modal: true
        x: (parent.width - width) / 2
        y: (parent.height - height) / 2
        font.pixelSize: 11
        standardButtons: Dialog.Ok | Dialog.Cancel

        contentItem: Label {
            text: qsTr("频道\"%1\"不存在，是否创建？").arg(backend.checkName)
            font.pixelSize: 11
            wrapMode: Text.Wrap
        }

        onAccepted: {
            doSubmit()
        }
    }

    //执行提交
    function doSubmit() {
        if (backend.submitCheck()) {
            successDialog.open()
        } else {
            warningDialog.text = qsTr("更新失败")
            warningDialog.open()
        }
    }

    //成功提示对话框
    Dialog {
        id: successDialog
        title: qsTr("成功")
        modal: true
        x: (parent.width - width) / 2
        y: (parent.height - height) / 2
        font.pixelSize: 11
        standardButtons: Dialog.Ok

        Label {
            text: qsTr("频道源已更新")
            font.pixelSize: 12
        }
    }

    //下一个确认对话框（值有变化时）
    Dialog {
        id: confirmNextDialog
        objectName: "confirmCheckChangeDialog"
        property var pendingAction: null
        implicitWidth: 380
        width: Math.min(implicitWidth, checkTab.width - 32)
        title: qsTr("数据已变更")
        modal: true
        x: (parent.width - width) / 2
        y: (parent.height - height) / 2
        font.pixelSize: 11
        contentItem: Label {
            text: qsTr("当前频道源有未保存的更改，切换前是否保存？")
            font.pixelSize: 11
            wrapMode: Text.Wrap
        }

        function finishSwitch(save) {
            if (save && !backend.submitCheck()) {
                warningDialog.text = qsTr("更新失败")
                warningDialog.open()
                return
            }
            const action = pendingAction
            close()
            if (action) action()
        }

        onClosed: pendingAction = null

        footer: DialogButtonBox {
            Button {
                text: qsTr("取消")
                DialogButtonBox.buttonRole: DialogButtonBox.RejectRole
            }
            Button {
                objectName: "discardCheckChangesButton"
                text: qsTr("不保存")
                DialogButtonBox.buttonRole: DialogButtonBox.ActionRole
                onClicked: confirmNextDialog.finishSwitch(false)
            }
            Button {
                objectName: "saveCheckChangesButton"
                text: qsTr("保存")
                DialogButtonBox.buttonRole: DialogButtonBox.ActionRole
                onClicked: confirmNextDialog.finishSwitch(true)
            }
        }
    }
}
