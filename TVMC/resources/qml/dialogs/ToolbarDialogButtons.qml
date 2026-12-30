import QtQuick.Controls
import ".." as Styling

DialogButtonBox {
    visible: count > 0
    delegate: Button {
        flat: true
        implicitHeight: Styling.Theme.actionHeight
        topPadding: 0
        bottomPadding: 0
    }
}
