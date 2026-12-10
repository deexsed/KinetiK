import QtQuick
import QtQuick.Controls
import KinetiK

ApplicationWindow {
    id: studio
    property alias dimmed: dimControl.checked
    width: 960
    height: 540
    visible: false
    title: "KinetiK Studio · Vulkan viewport"

    VulkanViewport {
        id: viewport
        anchors.fill: parent
        focus: true
        Keys.onEscapePressed: studio.close()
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
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.margins: 16
        text: checked ? qsTr("Restore brightness") : qsTr("Dim viewport")
        checkable: true
    }
}
