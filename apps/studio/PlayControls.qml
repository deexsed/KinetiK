pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic as Controls
import QtQuick.Layouts
import KinetiK
import KinetiK.Studio

RowLayout {
    id: controls
    required property StudioDocument document
    required property bool canStart
    spacing: StudioTheme.gap

    EditorButton {
        objectName: "playControl"
        text: controls.document.paused ? qsTr("Resume") : qsTr("Play")
        enabled: controls.document.playing ? controls.document.paused : controls.canStart
        onClicked: controls.document.play()
        Controls.ToolTip.visible: hovered
        Controls.ToolTip.text: controls.document.paused ? qsTr("Continue simulation")
                                                        : qsTr("Simulate a copy of the scene")
    }
    EditorButton {
        objectName: "pauseControl"
        visible: controls.document.playing
        enabled: visible && !controls.document.paused
        text: qsTr("Pause")
        onClicked: controls.document.pause()
    }
    EditorButton {
        objectName: "singleStepControl"
        visible: controls.document.playing
        enabled: controls.document.paused
        text: qsTr("Step")
        onClicked: controls.document.singleStep()
        Controls.ToolTip.visible: hovered
        Controls.ToolTip.text: qsTr("Advance one physics tick")
    }
    EditorButton {
        objectName: "restartControl"
        visible: controls.document.playing
        enabled: visible
        text: qsTr("Restart")
        onClicked: controls.document.restart()
        Controls.ToolTip.visible: hovered
        Controls.ToolTip.text: qsTr("Restart from the original scene")
    }
    EditorButton {
        objectName: "stopControl"
        visible: controls.document.playing
        enabled: visible
        text: qsTr("Stop")
        onClicked: controls.document.stop()
        Controls.ToolTip.visible: hovered
        Controls.ToolTip.text: qsTr("End simulation and return to the editor")
    }
}
