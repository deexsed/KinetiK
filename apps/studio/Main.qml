import QtQuick
import QtQuick.Controls
import KinetiK

ApplicationWindow {
    id: studio
    property alias dimmed: dimControl.checked
    property alias debugDraw: viewport.debugDraw
    width: 960
    height: 540
    visible: false
    title: "KinetiK Studio · Vulkan viewport"

    VulkanViewport {
        id: viewport
        objectName: "vulkanViewport"
        anchors.fill: parent
        focus: true
        Keys.onEscapePressed: studio.close()
        Keys.onPressed: event => {
            if (event.key === Qt.Key_D && !event.isAutoRepeat) {
                studio.dimmed = !studio.dimmed
                event.accepted = true
            } else if (event.key === Qt.Key_F3 && !event.isAutoRepeat) {
                viewport.debugDraw = !viewport.debugDraw
                event.accepted = true
            }
        }
        TapHandler {
            onTapped: viewport.forceActiveFocus()
        }
    }

    Rectangle {
        anchors.fill: viewport
        color: "#60000000"
        visible: dimControl.checked
    }

    Button {
        id: dimControl
        objectName: "dimControl"
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.margins: 16
        text: checked ? qsTr("Restore brightness") : qsTr("Dim viewport")
        checkable: true
        focusPolicy: Qt.StrongFocus
    }
}
