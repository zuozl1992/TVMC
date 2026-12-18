import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../IptvComponents"

Item {
    id: browseTab

    signal playSourceRequested(string sourceUrl)

    property var browseData: []
    property int currentPage: 0
    property int pageSize: 50
    property int totalRecords: browseData.length
    property int totalPages: Math.ceil(totalRecords / pageSize)

    //排序状态
    property int sortColumn: 0  // 默认按频道ID排序
    property bool sortAscending: true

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
        backend.sortBrowseData(backendSortColumn(sortColumn), sortAscending)
    }

    function backendSortColumn(col) {
        return col < 4 ? col : col + 1
    }

    function loadSortedData() {
        browseData = backend.getBrowseData()
        currentPage = 0
        listView.model = getPageData()
    }

    //获取列标题（支持翻译）
    function getColumnTitle(col) {
        var titles = [
            qsTr("频道ID"), qsTr("频道"), qsTr("分组"), qsTr("地址"),
            qsTr("宽"), qsTr("高"), qsTr("FPS"), qsTr("类型"), qsTr("备注")
        ]
        return titles[col] || ""
    }

    //获取列宽比例
    function getColumnRatio(col) {
        var ratios = [0.10, 0.12, 0.08, 0.28, 0.08, 0.08, 0.06, 0.08, 0.12]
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
        // Sort indices retain the backend's port-aware query mapping; the port
        // field is no longer shown as a separate table column.
        backend.sortBrowseData(backendSortColumn(col), sortAscending)
    }

    //获取排序指示符
    function getSortIndicator(col) {
        if (sortColumn !== col) return ""
        return sortAscending ? " ▲" : " ▼"
    }

    //获取当前页数据
    function getPageData() {
        var start = currentPage * pageSize
        var end = Math.min(start + pageSize, totalRecords)
        var result = []
        for (var i = start; i < end; i++) {
            result.push(browseData[i])
        }
        return result
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 4

        //工具栏
        RowLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: 36

            Label {
                text: qsTr("共 %1 条记录").arg(totalRecords)
                font.pixelSize: 12
            }
            Item { Layout.fillWidth: true }

            //分页控件
            RowLayout {
                spacing: 8

                IptvButton {
                    text: qsTr("上一页")
                    enabled: currentPage > 0
                    onClicked: {
                        currentPage--
                        listView.model = getPageData()
                    }
                }

                Label {
                    text: qsTr("第 %1/%2 页").arg(currentPage + 1).arg(totalPages)
                    font.pixelSize: 12
                }

                IptvButton {
                    text: qsTr("下一页")
                    enabled: currentPage < totalPages - 1
                    onClicked: {
                        currentPage++
                        listView.model = getPageData()
                    }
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

                    delegate: Rectangle {
                        width: listView.width
                        height: 26
                        color: index % 2 === 0 ? "#FFFFFF" : "#F5F5F5"

                        Row {
                            anchors.fill: parent
                            spacing: 0

                            Text { width: parent.width * getColumnRatio(0); height: parent.height; verticalAlignment: Text.AlignVCenter; leftPadding: 4; text: modelData.channelId || ""; font.pixelSize: 11 }
                            Text { width: parent.width * getColumnRatio(1); height: parent.height; verticalAlignment: Text.AlignVCenter; leftPadding: 4; text: modelData.name || ""; font.pixelSize: 11; elide: Text.ElideRight }
                            Text { width: parent.width * getColumnRatio(2); height: parent.height; verticalAlignment: Text.AlignVCenter; leftPadding: 4; text: modelData.group || ""; font.pixelSize: 11; elide: Text.ElideRight }
                            Text { width: parent.width * getColumnRatio(3); height: parent.height; verticalAlignment: Text.AlignVCenter; leftPadding: 4; text: modelData.ip || ""; font.pixelSize: 11; elide: Text.ElideRight }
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
