import QtQuick
import QtQuick.Controls.Basic as Controls
import KinetiK.Studio

Controls.TextField {
    id: field
    selectByMouse: true
    leftPadding: 8
    rightPadding: 8
    background: Rectangle {
        implicitHeight: StudioTheme.controlHeight
        radius: StudioTheme.controlRadius
        color: field.palette.base
        border.color: field.activeFocus ? field.palette.highlight : StudioTheme.controlBorder
    }
}
