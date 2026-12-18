import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import TVMC.Playback 1.0
import "../IptvComponents"

Item {
    id: page
    objectName: "channelPlaybackPage"
    clip: true

    property bool active: false
    property var sources: []
    property var channels: []
    property var expandedChannels: ({})
    property string selectedUrl: ""
    property string playbackError: ""
    property int selectedIndex: -1
    readonly property var selectedSource: selectedIndex >= 0 && selectedIndex < sources.length
        ? sources[selectedIndex] : null
    readonly property int selectedChannelIndex: selectedSource
        ? channels.findIndex(channel => channel.id === selectedSource.tv_id) : -1

    component PlaybackButton: IptvSmallButton {
        id: button
        contentItem: Label {
            text: button.text
            font: button.font
            color: button.enabled ? "white" : "#d0d9e3"
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
        background: Rectangle {
            implicitWidth: 64
            radius: 6
            color: !button.enabled ? "#3d4b5a"
                 : button.down ? "#124d87"
                 : button.checked ? "#384c66"
                 : button.hovered ? "#2687e7" : "#1976d2"
            border.width: !button.enabled || button.checked || button.visualFocus ? 1 : 0
            border.color: button.visualFocus ? "#d7e8f7" : "#697b8c"
        }
    }

    onActiveChanged: {
        expandedChannels = {}
        if (active) {
            refreshSources()
            listPanel.shown = true
            listHide.restart()
        } else {
            listHide.stop()
            controlsHide.stop()
            listPanel.shown = false
            controlPanel.shown = false
            stopPlayback()
        }
    }

    Connections {
        target: backend
        function onBrowseDataChanged() {
            if (page.active)
                page.refreshSources()
        }
    }

    function refreshSources() {
        const ordered = backend.getPlaybackSources()
        const grouped = []
        const byId = new Map()
        for (let index = 0; index < ordered.length; ++index) {
            const source = ordered[index]
            // channel_id is the displayed EPG ID and can be shared by different channels.
            let channel = byId.get(source.tv_id)
            if (!channel) {
                channel = { id: source.tv_id, number: source.channel_id, name: source.name, entries: [] }
                grouped.push(channel)
                byId.set(source.tv_id, channel)
            }
            channel.entries.push({ index: index, source: source })
        }
        sources = ordered
        channels = grouped
        selectedIndex = sources.findIndex(source => source.source_url === selectedUrl)
        if (selectedIndex < 0 && selectedUrl !== "") {
            stopPlayback()
            selectedUrl = ""
        }
        positionPlaylist()
    }

    function toggleChannel(id) {
        const expanded = Object.assign({}, expandedChannels)
        if (expanded[id])
            delete expanded[id]
        else
            expanded[id] = true
        expandedChannels = expanded
    }

    function positionPlaylist() {
        if (selectedChannelIndex < 0)
            return
        playlist.forceLayout()
        playlist.positionViewAtIndex(selectedChannelIndex, ListView.Contain)
    }

    function playSource(sourceUrl) {
        const index = sources.findIndex(source => source.source_url === sourceUrl)
        if (index >= 0)
            playIndex(index)
        else {
            stopPlayback()
            playbackError = qsTr("找不到该频道源。")
        }
    }

    function revealControls() {
        if (!active)
            return
        controlPanel.shown = true
        if (!controlsArea.engaged)
            controlsHide.restart()
    }

    function stopPlayback() {
        player.stop()
        playbackError = ""
    }

    function playIndex(index) {
        if (!active || index < 0 || index >= sources.length)
            return
        const source = sources[index]
        selectedUrl = source.source_url
        selectedIndex = index
        positionPlaylist()
        playbackError = ""
        const resolved = backend.resolvePlaybackSource(source.source_url, source.source_url_converted)
        if (!resolved.url) {
            player.stop()
            playbackError = resolved.error
        } else {
            player.play(resolved.url)
        }
    }

    function sourceDetails(source) {
        const parts = []
        if (source.width > 0 && source.height > 0)
            parts.push(source.width + "×" + source.height)
        if (source.fps > 0)
            parts.push(source.fps + " fps")
        if (source.hlg === 1)
            parts.push("HLG")
        return parts.join(" · ")
    }

    FfmpegPlayback {
        id: player
        objectName: "channelPlayer"
        anchors.fill: parent

        TapHandler {
            onTapped: page.revealControls()
        }
    }

    Timer {
        id: listHide
        interval: 1000
        onTriggered: {
            if (!listArea.engaged)
                listPanel.shown = false
        }
    }

    Timer {
        id: controlsHide
        interval: 1000
        onTriggered: {
            if (!controlsArea.engaged)
                controlPanel.shown = false
        }
    }

    Label {
        width: Math.min(parent.width - 24, 460)
        anchors.centerIn: parent
        horizontalAlignment: Text.AlignHCenter
        wrapMode: Text.Wrap
        textFormat: Text.PlainText
        color: "white"
        text: page.playbackError
              || (player.error !== "" ? qsTr("播放失败：%1").arg(player.error) : "")
              || (page.sources.length === 0 && !player.playing ? qsTr("没有可播放的频道源")
                  : player.source.toString() === "" ? qsTr("请选择要播放的频道源")
                  : player.playing && player.positionMs < 0
                      ? qsTr("正在加载频道源…") : "")
    }

    Item {
        id: listArea
        anchors.left: parent.left
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        width: listPanel.shown ? listPanel.width : 36
        readonly property bool engaged: listHover.hovered || playlist.moving || listScrollBar.pressed

        onEngagedChanged: {
            if (!page.active)
                return
            if (engaged) {
                listPanel.shown = true
                listHide.stop()
            } else {
                listHide.restart()
            }
        }

        HoverHandler {
            id: listHover
            enabled: page.active
            blocking: false
        }

        Rectangle {
            id: listPanel
            objectName: "playbackListPanel"
            property bool shown: false
            opacity: shown ? 1 : 0
            enabled: shown
            visible: opacity > 0
            Behavior on opacity { NumberAnimation { duration: 100 } }
            anchors {
                left: parent.left
                top: parent.top
                bottom: parent.bottom
            }
            width: Math.min(page.width * 0.4, Math.max(220, Math.min(320, page.width * 0.32)))
            color: "#88192330"

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 10
                spacing: 6

                Label {
                    text: qsTr("播放列表")
                    color: "white"
                    font.bold: true
                    leftPadding: 6
                }

                ListView {
                    id: playlist
                    objectName: "playbackSourceList"
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    spacing: 2
                    model: page.channels
                    currentIndex: page.selectedChannelIndex
                    ScrollBar.vertical: ScrollBar { id: listScrollBar }

                    delegate: Column {
                        id: channelRow
                        required property int index
                        required property var modelData
                        readonly property bool expanded: page.expandedChannels[modelData.id] === true
                        width: ListView.view.width - 8
                        spacing: 2

                        RowLayout {
                            width: parent.width
                            spacing: 2

                            ItemDelegate {
                                id: channelButton
                                objectName: "playbackChannel-" + channelRow.modelData.id
                                Layout.fillWidth: true
                                implicitHeight: 34
                                text: channelRow.modelData.number + "  " + channelRow.modelData.name
                                highlighted: channelRow.index === page.selectedChannelIndex
                                contentItem: Label {
                                    text: channelButton.text
                                    color: "white"
                                    elide: Text.ElideRight
                                    textFormat: Text.PlainText
                                    verticalAlignment: Text.AlignVCenter
                                }
                                background: Rectangle {
                                    radius: 5
                                    color: channelButton.highlighted ? "#3d607f"
                                           : channelButton.hovered || channelButton.activeFocus ? "#314456" : "transparent"
                                }
                                onClicked: page.playIndex(channelRow.modelData.entries[0].index)
                            }

                            ToolButton {
                                id: expandButton
                                objectName: "playbackExpand-" + channelRow.modelData.id
                                Layout.preferredWidth: 32
                                implicitHeight: 34
                                visible: channelRow.modelData.entries.length > 1
                                text: channelRow.expanded ? "▾" : "▸"
                                Accessible.name: channelRow.expanded ? qsTr("收起频道源") : qsTr("展开频道源")
                                contentItem: Label {
                                    text: expandButton.text
                                    color: "#d7e8f7"
                                    horizontalAlignment: Text.AlignHCenter
                                    verticalAlignment: Text.AlignVCenter
                                }
                                background: Rectangle {
                                    radius: 5
                                    color: expandButton.hovered || expandButton.activeFocus ? "#314456" : "transparent"
                                }
                                onClicked: page.toggleChannel(channelRow.modelData.id)
                            }
                        }

                        Column {
                            width: parent.width - 16
                            x: 16
                            spacing: 2

                            Repeater {
                                model: channelRow.expanded ? channelRow.modelData.entries : []

                                delegate: ItemDelegate {
                                    id: sourceButton
                                    required property var modelData
                                    objectName: "playbackSource-" + modelData.source.id
                                    readonly property string details: page.sourceDetails(modelData.source)
                                    width: parent.width
                                    text: modelData.source.source_url
                                    highlighted: modelData.index === page.selectedIndex
                                    contentItem: Column {
                                        spacing: 2
                                        Label {
                                            width: parent.width
                                            visible: text !== ""
                                            text: sourceButton.details
                                            color: "#d7e8f7"
                                            font.pixelSize: 11
                                        }
                                        Label {
                                            width: parent.width
                                            text: sourceButton.text
                                            color: "white"
                                            font.pixelSize: 11
                                            elide: Text.ElideRight
                                            textFormat: Text.PlainText
                                        }
                                    }
                                    background: Rectangle {
                                        radius: 5
                                        color: sourceButton.highlighted ? "#3d607f"
                                               : sourceButton.hovered || sourceButton.activeFocus ? "#314456" : "#182431"
                                    }
                                    onClicked: page.playIndex(modelData.index)
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    Item {
        id: controlsArea
        anchors.left: listArea.right
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: controlPanel.height + 16
        readonly property bool engaged: controlsHover.hovered || volumeSlider.pressed

        onEngagedChanged: {
            if (!page.active)
                return
            if (engaged) {
                controlPanel.shown = true
                controlsHide.stop()
            } else {
                controlsHide.restart()
            }
        }

        HoverHandler {
            id: controlsHover
            enabled: page.active
            blocking: false
        }

        Rectangle {
            id: controlPanel
            objectName: "playbackControlPanel"
            property bool shown: false
            opacity: shown ? 1 : 0
            enabled: shown
            visible: opacity > 0
            Behavior on opacity { NumberAnimation { duration: 100 } }
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 12
            anchors.horizontalCenter: parent.horizontalCenter
            width: Math.max(0, Math.min(parent.width - 24, Math.max(actions.implicitWidth,
                channelInfo.visible ? 440 : 0) + 24))
            height: controlContents.implicitHeight + 12
            radius: 8
            color: "#88192330"
            border.color: "#55708498"

            ColumnLayout {
                id: controlContents
                anchors.fill: parent
                anchors.leftMargin: 12
                anchors.rightMargin: 12
                anchors.topMargin: 6
                anchors.bottomMargin: 6
                spacing: 4

                ProgressBar {
                    objectName: "playbackProgress"
                    visible: player.playing && (indeterminate || player.durationMs > 0)
                    Layout.fillWidth: true
                    from: 0
                    to: Math.max(1, player.durationMs)
                    value: Math.max(0, Math.min(player.positionMs, to))
                    indeterminate: player.playing && player.positionMs < 0
                }

                RowLayout {
                    id: channelInfo
                    visible: player.playing && (page.selectedSource !== null || live)
                    readonly property bool live: player.positionMs >= 0 && player.durationMs <= 0
                    Layout.fillWidth: true
                    spacing: 8

                    Label {
                        visible: channelInfo.live
                        color: "white"
                        text: qsTr("直播")
                        font.pixelSize: 11
                        font.bold: true
                    }
                    Label {
                        objectName: "playbackChannelName"
                        visible: text !== ""
                        Layout.fillWidth: true
                        color: "white"
                        text: page.selectedSource ? page.selectedSource.name : ""
                        textFormat: Text.PlainText
                        elide: Text.ElideRight
                        font.pixelSize: 12
                    }
                    Label {
                        objectName: "playbackChannelFormat"
                        visible: text !== ""
                        Layout.fillWidth: !page.selectedSource
                        color: "#d7e8f7"
                        text: {
                            const source = page.selectedSource
                            if (!source)
                                return ""
                            const details = page.sourceDetails(source)
                            const audio = player.surround51 ? qsTr("5.1声道") : ""
                            return [details, audio].filter(part => part !== "").join(" · ")
                        }
                        font.pixelSize: 11
                    }
                    Image {
                        objectName: "playbackChannelLogo"
                        readonly property string logoName: page.selectedSource?.logo_name || ""
                        readonly property string baseUrl: backend.fileUrl.trim()
                        visible: status === Image.Ready
                        Layout.preferredWidth: 78
                        Layout.preferredHeight: 28
                        asynchronous: true
                        fillMode: Image.PreserveAspectFit
                        source: player.playing && logoName !== "" && baseUrl !== ""
                            ? baseUrl.replace(/\/+$/, "") + "/" + logoName : ""
                    }
                }

                RowLayout {
                    id: actions
                    Layout.fillWidth: true
                    spacing: 8

                    PlaybackButton {
                        objectName: "previousPlaybackSource"
                        text: qsTr("上一个")
                        enabled: page.selectedIndex > 0
                        onClicked: page.playIndex(page.selectedIndex - 1)
                    }
                    PlaybackButton {
                        objectName: "nextPlaybackSource"
                        text: qsTr("下一个")
                        enabled: page.selectedIndex + 1 < page.sources.length
                        onClicked: page.playIndex(page.selectedIndex + 1)
                    }
                    PlaybackButton {
                        objectName: "stopChannelPlayback"
                        text: qsTr("停止")
                        enabled: player.source.toString() !== ""
                        onClicked: page.stopPlayback()
                    }

                    Item { Layout.preferredWidth: 6 }

                    Label { text: qsTr("音量"); color: "white" }
                    Slider {
                        id: volumeSlider
                        Layout.preferredWidth: 112
                        Layout.minimumWidth: 60
                        Layout.fillWidth: true
                        from: 0
                        to: 1
                        value: player.volume
                        onMoved: {
                            player.volume = value
                            page.revealControls()
                        }
                        Accessible.name: qsTr("音量")
                    }
                    PlaybackButton {
                        text: qsTr("静音")
                        checkable: true
                        checked: player.muted
                        onToggled: {
                            player.muted = checked
                            page.revealControls()
                        }
                    }
                }
            }
        }
    }
}
