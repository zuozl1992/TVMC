import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ".." as Styling

Dialog {
    id: dialog
    default property alias body: bodyLayout.data

    parent: Overlay.overlay
    anchors.centerIn: parent
    modal: true
    width: Math.min(700, Math.max(0, (parent?.width ?? 0) - 32))
    height: Math.min(implicitHeight, Math.max(0, (parent?.height ?? 0) - 32))
    standardButtons: Dialog.Close
    padding: 24
    topPadding: 16
    bottomPadding: 12
    font.pixelSize: Styling.Theme.fontSizeSmall

    background: Rectangle {
        color: Styling.Theme.surface
        radius: 12
        border.color: Styling.Theme.border
    }

    header: Label {
        text: dialog.title
        elide: Text.ElideRight
        font.pixelSize: 20
        font.bold: true
        leftPadding: dialog.leftPadding
        rightPadding: dialog.rightPadding
        topPadding: 18
    }

    footer: ToolbarDialogButtons {
        implicitHeight: Styling.Theme.actionHeight + topPadding + bottomPadding
        leftPadding: dialog.leftPadding
        rightPadding: dialog.rightPadding
        topPadding: 4
        bottomPadding: 8
        background: null
    }

    contentItem: ScrollView {
        id: view
        clip: true
        contentWidth: availableWidth
        contentHeight: bodyLayout.implicitHeight
        implicitHeight: contentHeight
        ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

        ColumnLayout {
            id: bodyLayout
            width: view.availableWidth
        }
    }
}
