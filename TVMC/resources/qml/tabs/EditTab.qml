import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../IptvComponents"

Item {
    id: editTab

    property var channelData: []
    property string searchText: ""
    readonly property var filteredChannels: filterChannels(channelData, searchText)
    readonly property var channelIdCounts: countChannelIds(channelData)
    readonly property var epgNames: new Set(backend.epgChannelNames)
    readonly property color warningColor: "#c62828"
    property int selectedRow: -1
    property int currentPage: 0
    property int pageSize: 50
    property int totalRecords: filteredChannels.length
    property int totalPages: Math.ceil(totalRecords / pageSize)

    component EditCheckSwitch: Switch {
        id: control
        required property Button referenceButton
        implicitHeight: referenceButton.implicitHeight
        font.pixelSize: 12
        topPadding: 0
        bottomPadding: 0
        spacing: 4
        ToolTip.visible: hovered && !checked
        ToolTip.delay: 450

        // Match the painted button height, excluding the Material insets.
        Binding {
            target: control.indicator
            property: "scale"
            value: Math.min(1, control.referenceButton.background.height / control.indicator.height)
            when: control.indicator !== null && control.indicator.height > 0
        }
    }

    ToolTip {
        id: checkSummary
        parent: editTab
        x: parent.width - width - 8
        y: editToolbar.y + editToolbar.height + 4
        modal: false
        focus: false
        font.pixelSize: 12
    }

    Dialog {
        id: matchDialog
        anchors.centerIn: parent
        modal: true
        width: Math.min(420, editTab.width)
        title: qsTr("匹配EPG")
        standardButtons: Dialog.Ok
        contentItem: Label {
            id: matchResult
            wrapMode: Text.Wrap
        }
    }

    //排序状态
    property int sortColumn: 0
    property bool sortAscending: true

    Component.onCompleted: {
        refreshData()
    }

    //监听数据变更信号
    Connections {
        target: backend
        function onChannelDataChanged() {
            refreshData()
        }
    }

    function refreshData() {
        var page = currentPage
        selectedRow = -1
        sortData(backend.getChannelData())
        currentPage = Math.min(page, Math.max(0, totalPages - 1))
    }

    function saveField(channel, field, value) {
        if (value === (channel[field] || ""))
            return value
        if (backend.updateChannel(channel.id, field, value)) {
            channel[field] = value
            return value
        }
        return channel[field] || ""
    }

    //获取列标题（支持翻译）
    function getColumnTitle(col) {
        var titles = [
            qsTr("频道ID"), qsTr("源数量"), qsTr("频道"), qsTr("分组"),
            qsTr("LOGO"), qsTr("描述")
        ]
        return titles[col] || ""
    }

    //获取列宽比例
    function getColumnRatio(col) {
        var ratios = [0.08, 0.08, 0.18, 0.12, 0.16, 0.38]
        return ratios[col] || 0.1
    }

    //点击表头排序（本地排序）
    function onHeaderClicked(col) {
        if (sortColumn === col) {
            sortAscending = !sortAscending
        } else {
            sortColumn = col
            sortAscending = true
        }
        selectedRow = -1
        currentPage = 0
        sortData(channelData)
    }

    function sortData(rows) {
        channelData = rows.slice().sort(function(a, b) {
            if (sortColumn === 1) {
                var diff = a.sourceCount - b.sourceCount
                return sortAscending ? diff : -diff
            }
            var va, vb
            switch(sortColumn) {
            case 0: va = a.channelId || ""; vb = b.channelId || ""; break;
            case 2: va = a.name || ""; vb = b.name || ""; break;
            case 3: va = a.group || ""; vb = b.group || ""; break;
            case 4: va = a.logoName || ""; vb = b.logoName || ""; break;
            case 5: va = a.describe || ""; vb = b.describe || ""; break;
            default: va = a.channelId || ""; vb = b.channelId || "";
            }
            //尝试数字排序
            var na = parseInt(va), nb = parseInt(vb)
            if (!isNaN(na) && !isNaN(nb)) {
                return sortAscending ? na - nb : nb - na
            }
            var cmp = va.localeCompare(vb)
            return sortAscending ? cmp : -cmp
        })
    }

    function filterChannels(rows, keyword) {
        if (!keyword) return rows
        return rows.filter(function(row) {
            return [row.channelId, row.name, row.describe].some(function(value) {
                return (value || "").toLowerCase().includes(keyword)
            })
        })
    }

    function countChannelIds(rows) {
        var counts = Object.create(null)
        for (var row of rows) {
            var id = (row.channelId || "").trim()
            if (id && id !== "0")
                counts[id] = (counts[id] || 0) + 1
        }
        return counts
    }

    function duplicateIdSummary() {
        var duplicateIds = 0
        var affectedChannels = 0
        for (var id in channelIdCounts) {
            if (channelIdCounts[id] > 1) {
                ++duplicateIds
                affectedChannels += channelIdCounts[id]
            }
        }
        return qsTr("重复 ID：%1 组，涉及 %2 个频道。").arg(duplicateIds).arg(affectedChannels)
    }

    function epgNameUnmatched(name) {
        return epgNames.size > 0 && !epgNames.has((name || "").trim())
    }

    function epgNameSummary() {
        if (epgNames.size === 0)
            return qsTr("EPG 尚未加载，请检查 EPG 配置或等待下载完成。")
        var unmatched = channelData.filter(row => epgNameUnmatched(row.name)).length
        return qsTr("EPG 名称未匹配：%1 个频道。").arg(unmatched)
    }

    function applySearch() {
        var keyword = searchField.text.trim().toLowerCase()
        if (searchText === keyword) return
        selectedRow = -1
        currentPage = 0
        searchText = keyword
    }

    //获取排序指示符
    function getSortIndicator(col) {
        if (sortColumn !== col) return ""
        return sortAscending ? " ▲" : " ▼"
    }

    //获取当前页数据
    function getPageData() {
        var start = currentPage * pageSize
        return filteredChannels.slice(start, start + pageSize)
    }

    Timer {
        id: searchTimer
        interval: 180
        onTriggered: editTab.applySearch()
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 4

        RowLayout {
            Layout.fillWidth: true

            TextField {
                id: searchField
                objectName: "channelSearchField"
                Layout.fillWidth: true
                Layout.preferredHeight: clearButton.implicitHeight - clearButton.topInset - clearButton.bottomInset
                Layout.alignment: Qt.AlignVCenter
                topPadding: 2
                bottomPadding: 2
                font.pixelSize: 12
                placeholderText: qsTr("搜索频道名称、ID 或描述")
                onTextEdited: searchTimer.restart()
                onAccepted: {
                    searchTimer.stop()
                    editTab.applySearch()
                }
            }

            IptvButton {
                id: clearButton
                text: qsTr("清空搜索")
                font.pixelSize: 12
                enabled: searchField.text.length > 0
                onClicked: {
                    searchTimer.stop()
                    searchField.clear()
                    editTab.applySearch()
                }
            }
        }

        //工具栏
        RowLayout {
            id: editToolbar
            Layout.fillWidth: true
            Layout.preferredHeight: 36

            Label {
                text: searchText ? qsTr("%1 / %2 条记录").arg(totalRecords).arg(channelData.length)
                                 : qsTr("共 %1 条记录").arg(totalRecords)
                font.pixelSize: 12
            }
            Item { Layout.fillWidth: true }

            EditCheckSwitch {
                id: duplicateIdSwitch
                referenceButton: nextPageButton
                text: qsTr("检查重复ID")
                ToolTip.text: qsTr("将所有重复的频道 ID 标红，包括其他页上的记录。")
                onToggled: {
                    if (checked)
                        checkSummary.show(editTab.duplicateIdSummary(), 4500)
                }
            }

            EditCheckSwitch {
                id: epgNameSwitch
                referenceButton: nextPageButton
                text: qsTr("检查EPG名称")
                ToolTip.text: epgNames.size > 0
                              ? qsTr("将无法在 EPG 中匹配的频道名称标红。")
                              : qsTr("EPG 尚未加载，请检查 EPG 配置或等待下载完成。")
                onToggled: {
                    if (checked)
                        checkSummary.show(editTab.epgNameSummary(), 4500)
                }
            }

            //分页控件
            RowLayout {
                spacing: 8

                IptvButton {
                    text: qsTr("上一页")
                    enabled: currentPage > 0
                    onClicked: currentPage--
                }

                Label {
                    text: qsTr("第 %1/%2 页").arg(totalPages ? currentPage + 1 : 0).arg(totalPages)
                    font.pixelSize: 12
                }

                IptvButton {
                    id: nextPageButton
                    text: qsTr("下一页")
                    enabled: currentPage < totalPages - 1
                    onClicked: currentPage++
                }
            }

            IptvButton {
                text: qsTr("刷新")
                onClicked: refreshData()
            }

            IptvButton {
                text: qsTr("匹配EPG")
                onClicked: {
                    matchResult.text = backend.matchAllChannelsToEpg()
                    matchDialog.open()
                }
            }
        }

        //表格区域
        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            border.color: "#E0E0E0"
            border.width: 1

            ColumnLayout {
                anchors.fill: parent
                spacing: 0

                //可点击的表头
                Rectangle {
                    Layout.fillWidth: true
                    height: 30
                    color: "#E3F2FD"

                    Row {
                        anchors.fill: parent
                        spacing: 0

                        Repeater {
                            model: 6

                            Rectangle {
                                width: parent.width * getColumnRatio(index)
                                height: 30
                                color: headerMouseArea.containsMouse ? "#BBDEFB" : "transparent"
                                border.color: "#BBDEFB"
                                border.width: 1

                                Text {
                                    anchors.centerIn: parent
                                    text: getColumnTitle(index) + getSortIndicator(index)
                                    font.bold: true
                                    font.pixelSize: 11
                                    color: sortColumn === index ? "#0D47A1" : "#1565C0"
                                }

                                MouseArea {
                                    id: headerMouseArea
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: onHeaderClicked(index)
                                }
                            }
                        }
                    }
                }

                //数据列表（可编辑）
                ListView {
                    id: listView
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    model: getPageData()
                    boundsBehavior: Flickable.StopAtBounds
                    flickableDirection: Flickable.VerticalFlick

                    Label {
                        anchors.centerIn: parent
                        visible: totalRecords === 0 && searchText !== ""
                        text: qsTr("没有符合条件的记录")
                        font.pixelSize: 12
                    }

                    delegate: Rectangle {
                        width: listView.width
                        height: 29
                        property int globalIndex: currentPage * pageSize + index
                        color: selectedRow === globalIndex ? "#E3F2FD" : (index % 2 === 0 ? "#FFFFFF" : "#F5F5F5")

                        MouseArea {
                            anchors.fill: parent
                            onClicked: selectedRow = globalIndex
                        }

                        Row {
                            anchors.fill: parent
                            spacing: 0

                            //频道ID（可编辑）
                            TextField {
                                objectName: "channelIdField"
                                width: parent.width * getColumnRatio(0); height: parent.height
                                verticalAlignment: TextInput.AlignVCenter
                                text: modelData.channelId || ""
                                color: duplicateIdSwitch.checked && channelIdCounts[(modelData.channelId || "").trim()] > 1
                                       ? editTab.warningColor : palette.text
                                font.pixelSize: 11
                                background: Rectangle { color: "transparent" }
                                onEditingFinished: text = editTab.saveField(modelData, "channelId", text)
                            }

                            Label {
                                width: parent.width * getColumnRatio(1); height: parent.height
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                                text: modelData.sourceCount
                                font.pixelSize: 11
                            }

                            TextField {
                                objectName: "channelNameField"
                                width: parent.width * getColumnRatio(2); height: parent.height
                                verticalAlignment: TextInput.AlignVCenter
                                text: modelData.name || ""
                                color: epgNameSwitch.checked && editTab.epgNameUnmatched(modelData.name)
                                       ? editTab.warningColor : palette.text
                                font.pixelSize: 11
                                background: Rectangle { color: "transparent" }
                                onEditingFinished: text = editTab.saveField(modelData, "name", text)
                            }

                            ComboBox {
                                id: groupCombo
                                objectName: "channelGroup_" + modelData.id
                                width: parent.width * getColumnRatio(3); height: parent.height
                                model: backend.channelGroupOptions
                                textRole: "label"
                                valueRole: "value"
                                editable: false
                                currentIndex: {
                                    var options = backend.channelGroupOptions
                                    for (var i = 0; i < options.length; i++) {
                                        if (options[i].value === modelData.group)
                                            return i
                                    }
                                    return -1
                                }
                                //历史分组只显示，不自动改写，也不加入可选列表。
                                displayText: currentIndex >= 0 ? currentText : (modelData.group || "")
                                font.pixelSize: 11
                                leftPadding: 4
                                rightPadding: 16
                                topPadding: 0
                                bottomPadding: 0
                                popup.width: Math.max(width, 140)
                                contentItem: Text {
                                    text: groupCombo.displayText
                                    font: groupCombo.font
                                    verticalAlignment: Text.AlignVCenter
                                    elide: Text.ElideRight
                                }
                                indicator: Text {
                                    text: "▾"
                                    font.pixelSize: 11
                                    x: groupCombo.width - width - 4
                                    y: (groupCombo.height - height) / 2
                                }
                                background: Rectangle { color: "transparent" }
                                onActivated: function(index) {
                                    var saved = editTab.saveField(modelData, "group", valueAt(index))
                                    currentIndex = indexOfValue(saved)
                                }
                            }

                            TextField {
                                width: parent.width * getColumnRatio(4); height: parent.height
                                verticalAlignment: TextInput.AlignVCenter
                                text: modelData.logoName || ""
                                font.pixelSize: 11
                                background: Rectangle { color: "transparent" }
                                onEditingFinished: text = editTab.saveField(modelData, "logoName", text)
                            }

                            TextField {
                                width: parent.width * getColumnRatio(5); height: parent.height
                                verticalAlignment: TextInput.AlignVCenter
                                text: modelData.describe || ""
                                font.pixelSize: 11
                                background: Rectangle { color: "transparent" }
                                onEditingFinished: text = editTab.saveField(modelData, "describe", text)
                            }
                        }
                    }

                    ScrollBar.vertical: ScrollBar {}
                }
            }
        }
    }
}
