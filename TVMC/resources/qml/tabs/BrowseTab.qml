import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import "../IptvComponents"

Item {
    id: browseTab

    signal playSourceRequested(string sourceUrl)

    component FilterCombo: ComboBox {
        id: control
        Layout.alignment: Qt.AlignVCenter
        topPadding: 0
        bottomPadding: 0
        font.pixelSize: 12
        contentItem: Text {
            text: control.displayText
            font: control.font
            color: control.enabled ? control.Material.foreground : control.Material.hintTextColor
            leftPadding: 8
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
        }
    }

    property var browseData: []
    property string searchText: ""
    readonly property int fccColumn: 3
    readonly property bool hasFilters: searchText !== "" || typeFilter.currentIndex > 0 || hlgFilter.currentIndex > 0
    readonly property var filteredSources: filterSources(browseData, searchText,
                                                          typeFilter.currentIndex > 0 ? typeFilter.currentText : "",
                                                          hlgFilter.currentValue, sortColumn === fccColumn,
                                                          sortAscending)
    property int currentPage: 0
    property int pageSize: 50
    property int totalRecords: filteredSources.length
    property int totalPages: Math.ceil(totalRecords / pageSize)

    //排序状态
    property int sortColumn: 0  // 默认按频道ID排序
    property bool sortAscending: true
    property int lastBackendSortColumn: 0
    property bool lastBackendSortAscending: true

    Component.onCompleted: {
        refreshData()
    }

    //监听数据变更信号
    Connections {
        target: backend
        function onBrowseDataChanged() {
            loadSortedData()
        }
    }

    function refreshData() {
        backend.sortBrowseData(lastBackendSortColumn, lastBackendSortAscending)
    }

    function loadSortedData() {
        browseData = backend.getBrowseData()
        currentPage = Math.min(currentPage, Math.max(0, totalPages - 1))
    }

    //获取列标题（支持翻译）
    function getColumnTitle(col) {
        var titles = [
            qsTr("频道ID"), qsTr("频道"), qsTr("地址"), "FCC",
            qsTr("宽"), qsTr("高"), qsTr("FPS"), qsTr("类型"), qsTr("备注")
        ]
        return titles[col] || ""
    }

    //获取列宽比例
    function getColumnRatio(col) {
        var ratios = [0.09, 0.13, 0.26, 0.16, 0.06, 0.06, 0.06, 0.08, 0.10]
        return ratios[col] || 0.1
    }

    //点击表头排序
    function onHeaderClicked(col) {
        if (sortColumn === col) {
            sortAscending = !sortAscending
        } else {
            sortColumn = col
            sortAscending = true
        }
        currentPage = 0
        // FCC is sorted only in the view; exports keep the existing database order.
        if (col !== fccColumn) {
            lastBackendSortColumn = [0, 1, 3, -1, 5, 6, 7, 8][col]
            lastBackendSortAscending = sortAscending
            refreshData()
        }
    }

    //获取排序指示符
    function getSortIndicator(col) {
        if (sortColumn !== col) return ""
        return sortAscending ? " ▲" : " ▼"
    }

    //获取当前页数据
    function getPageData() {
        var start = currentPage * pageSize
        return filteredSources.slice(start, start + pageSize)
    }

    function filterSources(rows, keyword, type, hlg, byFcc, ascending) {
        var matches = rows.filter(function(row) {
            if (type && row.baseType !== type) return false
            if (hlg !== undefined && hlg !== -2 && row.hlg !== hlg) return false
            return !keyword || [row.channelId, row.name, row.ip].some(function(value) {
                return (value || "").toLowerCase().includes(keyword)
            })
        })
        if (byFcc) {
            matches.sort(function(a, b) {
                var cmp = (a.fcc || "").localeCompare(b.fcc || "")
                return ascending ? cmp : -cmp
            })
        }
        return matches
    }

    function applySearch() {
        var keyword = searchField.text.trim().toLowerCase()
        if (searchText === keyword) return
        currentPage = 0
        searchText = keyword
    }

    Timer {
        id: searchTimer
        interval: 180
        onTriggered: browseTab.applySearch()
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 4

        RowLayout {
            id: searchBar
            Layout.fillWidth: true
            readonly property real fieldHeight: clearButton.implicitHeight - clearButton.topInset - clearButton.bottomInset

            TextField {
                id: searchField
                objectName: "sourceSearchField"
                Layout.fillWidth: true
                Layout.preferredHeight: searchBar.fieldHeight
                Layout.alignment: Qt.AlignVCenter
                topPadding: 2
                bottomPadding: 2
                font.pixelSize: 12
                placeholderText: qsTr("搜索频道名称、ID 或原始地址")
                onTextEdited: searchTimer.restart()
                onAccepted: {
                    searchTimer.stop()
                    browseTab.applySearch()
                }
            }

            FilterCombo {
                id: typeFilter
                objectName: "sourceTypeFilter"
                Layout.preferredWidth: 120
                Layout.preferredHeight: searchBar.fieldHeight
                model: [qsTr("全部类型"), "8K", "4K", "HD", "SD", "TS"]
                onActivated: currentPage = 0
            }

            FilterCombo {
                id: hlgFilter
                objectName: "sourceHlgFilter"
                Layout.preferredWidth: 125
                Layout.preferredHeight: searchBar.fieldHeight
                textRole: "label"
                valueRole: "status"
                model: [{ label: qsTr("HLG：全部"), status: -2 },
                        { label: qsTr("HLG：是"), status: 1 },
                        { label: qsTr("HLG：否"), status: 0 },
                        { label: qsTr("HLG：未知"), status: -1 }]
                onActivated: currentPage = 0
            }

            IptvButton {
                id: clearButton
                text: qsTr("清空筛选")
                font.pixelSize: 12
                enabled: hasFilters || searchField.text.length > 0
                onClicked: {
                    searchTimer.stop()
                    searchField.clear()
                    typeFilter.currentIndex = 0
                    hlgFilter.currentIndex = 0
                    currentPage = 0
                    browseTab.applySearch()
                }
            }
        }

        //工具栏
        RowLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: 36

            Label {
                text: hasFilters ? qsTr("%1 / %2 条记录").arg(totalRecords).arg(browseData.length)
                                 : qsTr("共 %1 条记录").arg(totalRecords)
                font.pixelSize: 12
            }
            Item { Layout.fillWidth: true }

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
                    text: qsTr("下一页")
                    enabled: currentPage < totalPages - 1
                    onClicked: currentPage++
                }
            }

            IptvButton {
                text: qsTr("刷新")
                onClicked: refreshData()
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
                            model: 9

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
                                    enabled: index !== 8
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: onHeaderClicked(index)
                                }
                            }
                        }
                    }
                }

                //数据列表
                ListView {
                    id: listView
                    objectName: "browseSourceList"
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    model: getPageData()
                    boundsBehavior: Flickable.StopAtBounds
                    flickableDirection: Flickable.VerticalFlick

                    Label {
                        anchors.centerIn: parent
                        visible: totalRecords === 0 && hasFilters
                        text: qsTr("没有符合条件的记录")
                        font.pixelSize: 12
                    }

                    delegate: Rectangle {
                        width: listView.width
                        height: 26
                        color: index % 2 === 0 ? "#FFFFFF" : "#F5F5F5"

                        Row {
                            anchors.fill: parent
                            spacing: 0

                            Text { width: parent.width * getColumnRatio(0); height: parent.height; verticalAlignment: Text.AlignVCenter; leftPadding: 4; text: modelData.channelId || ""; font.pixelSize: 11 }
                            Text { width: parent.width * getColumnRatio(1); height: parent.height; verticalAlignment: Text.AlignVCenter; leftPadding: 4; text: modelData.name || ""; font.pixelSize: 11; elide: Text.ElideRight }
                            Text { width: parent.width * getColumnRatio(2); height: parent.height; verticalAlignment: Text.AlignVCenter; leftPadding: 4; text: modelData.ip || ""; font.pixelSize: 11; elide: Text.ElideRight }
                            Text { width: parent.width * getColumnRatio(3); height: parent.height; verticalAlignment: Text.AlignVCenter; leftPadding: 4; text: modelData.fcc || ""; font.pixelSize: 11; elide: Text.ElideRight }
                            Text { width: parent.width * getColumnRatio(4); height: parent.height; verticalAlignment: Text.AlignVCenter; leftPadding: 4; text: modelData.width || ""; font.pixelSize: 11 }
                            Text { width: parent.width * getColumnRatio(5); height: parent.height; verticalAlignment: Text.AlignVCenter; leftPadding: 4; text: modelData.height || ""; font.pixelSize: 11 }
                            Text { width: parent.width * getColumnRatio(6); height: parent.height; verticalAlignment: Text.AlignVCenter; leftPadding: 4; text: modelData.fps || ""; font.pixelSize: 11 }
                            Text { width: parent.width * getColumnRatio(7); height: parent.height; verticalAlignment: Text.AlignVCenter; leftPadding: 4; text: modelData.type || ""; font.pixelSize: 11 }
                            Text { width: parent.width * getColumnRatio(8); height: parent.height; verticalAlignment: Text.AlignVCenter; leftPadding: 4; text: modelData.notes || ""; font.pixelSize: 11; elide: Text.ElideRight }
                        }

                        MouseArea {
                            anchors.fill: parent
                            cursorShape: Qt.PointingHandCursor
                            onDoubleClicked: browseTab.playSourceRequested(modelData.ip)
                        }
                    }

                    ScrollBar.vertical: ScrollBar {}
                }
            }
        }
    }
}
