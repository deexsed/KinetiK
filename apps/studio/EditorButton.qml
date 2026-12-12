import QtQuick
import QtQuick.Controls.Basic as Controls
import KinetiK.Studio

Controls.Button {
    id: button
    hoverEnabled: true
    focusPolicy: Qt.StrongFocus
    padding: 5
    horizontalPadding: 9
    icon.width: StudioTheme.iconSize
    icon.height: StudioTheme.iconSize
    readonly property color labelColor: enabled ? StudioTheme.textPrimary : StudioTheme.textDisabled
    palette.buttonText: labelColor
    palette.brightText: labelColor
    icon.color: labelColor
    background: Rectangle {
        implicitWidth: 0
        implicitHeight: StudioTheme.controlHeight
        radius: StudioTheme.controlRadius
        color: !button.enabled ? "transparent" : button.down ? StudioTheme.buttonPressed
               : button.checked ? StudioTheme.buttonSelected : button.hovered ? StudioTheme.buttonHovered : button.palette.button
        border.color: button.visualFocus || button.checked ? button.palette.highlight : StudioTheme.controlBorder
        border.width: button.enabled ? (button.visualFocus ? 2 : 1) : 0
    }
}
