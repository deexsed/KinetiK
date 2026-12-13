pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic as Controls
import QtQuick.Layouts
import KinetiK
import KinetiK.Studio

ColumnLayout {
    id: panel
    required property StudioDocument document
    readonly property bool editing: azimuth.editing || elevation.editing || intensity.editing
                                    || ambient.editing || exposure.editing
    spacing: StudioTheme.gap

    function commitPending(): bool {
        return azimuth.commitPending() && elevation.commitPending() && intensity.commitPending()
            && ambient.commitPending() && exposure.commitPending()
    }

    component LightControl: ColumnLayout {
        id: row
        required property int field
        required property string caption
        required property string controlName
        required property real current
        required property real minimum
        required property real maximum
        required property real step
        readonly property bool editing: input.activeFocus
        onCurrentChanged: input.setValue(current)
        function commitPending(): bool {
            if (!input.edited)
                return true
            if (!input.readyToApply || !panel.document.previewLighting(field, input.parsedValue)
                || !panel.document.commitLighting())
                return false
            input.setValue(current)
            return true
        }
        Layout.fillWidth: true
        spacing: 0

        Controls.Label {
            text: row.caption
            color: StudioTheme.textSecondary
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: StudioTheme.gap
            Controls.Slider {
                id: slider
                objectName: row.controlName + "Slider"
                Accessible.name: row.caption
                Layout.fillWidth: true
                Layout.minimumWidth: StudioTheme.sliderHandleSize * 3
                from: row.minimum
                to: row.maximum
                stepSize: row.step
                value: row.current
                snapMode: Controls.Slider.SnapAlways
                focusPolicy: Qt.StrongFocus
                property bool cancelled: false
                onMoved: {
                    // Release can emit a final moved signal after pressed became false.
                    if (cancelled) {
                        value = Qt.binding(() => row.current)
                        return
                    }
                    if (panel.document.previewLighting(row.field, value) && !pressed)
                        panel.document.commitLighting()
                }
                onPressedChanged: {
                    if (pressed)
                        cancelled = false
                    else if (!cancelled)
                        panel.document.commitLighting()
                }
                Keys.onEscapePressed: {
                    cancelled = true
                    panel.document.cancelLighting()
                }
                background: Rectangle {
                    x: slider.leftPadding
                    y: (slider.height - height) / 2
                    width: slider.availableWidth
                    height: StudioTheme.sliderTrackHeight
                    radius: height / 2
                    color: StudioTheme.controlBorder
                    Rectangle {
                        width: slider.visualPosition * parent.width
                        height: parent.height
                        radius: parent.radius
                        color: StudioTheme.accent
                    }
                }
                handle: Rectangle {
                    x: slider.leftPadding + slider.visualPosition * (slider.availableWidth - width)
                    y: (slider.height - height) / 2
                    implicitWidth: StudioTheme.sliderHandleSize
                    implicitHeight: StudioTheme.sliderHandleSize
                    radius: width / 2
                    color: slider.pressed ? StudioTheme.accent : StudioTheme.textPrimary
                    border.color: slider.visualFocus ? StudioTheme.accent : StudioTheme.panelBackground
                    border.width: slider.visualFocus ? 3 : 1
                }
            }
            NumericField {
                id: input
                objectName: row.controlName + "Value"
                Accessible.name: row.caption
                Layout.preferredWidth: StudioTheme.lightingValueWidth
                minimum: row.minimum
                maximum: row.maximum
                horizontalAlignment: Text.AlignRight
                Component.onCompleted: setValue(row.current)
                onAccepted: row.commitPending()
                onActiveFocusChanged: if (!activeFocus && !row.commitPending()) setValue(row.current)
                Keys.onEscapePressed: setValue(row.current)
            }
        }
    }

    LightControl {
        id: azimuth
        field: StudioDocument.SunAzimuth
        controlName: "sunAzimuth"
        caption: qsTr("Sun azimuth (°)")
        current: panel.document.sunAzimuth
        minimum: 0; maximum: 360; step: 1
    }
    LightControl {
        id: elevation
        field: StudioDocument.SunElevation
        controlName: "sunElevation"
        caption: qsTr("Sun elevation (°)")
        current: panel.document.sunElevation
        minimum: 5; maximum: 90; step: 1
    }
    LightControl {
        id: intensity
        field: StudioDocument.SunIntensity
        controlName: "sunIntensity"
        caption: qsTr("Sun intensity")
        current: panel.document.sunIntensity
        minimum: 0; maximum: 20; step: 0.1
    }
    LightControl {
        id: ambient
        field: StudioDocument.AmbientLight
        controlName: "ambientLight"
        caption: qsTr("Ambient light")
        current: panel.document.ambientLight
        minimum: 0; maximum: 2; step: 0.01
    }
    LightControl {
        id: exposure
        field: StudioDocument.Exposure
        controlName: "exposure"
        caption: qsTr("Exposure (EV)")
        current: panel.document.exposure
        minimum: -5; maximum: 5; step: 0.1
    }
    EditorButton {
        objectName: "resetLightingControl"
        text: qsTr("Reset lighting")
        onClicked: panel.document.resetLighting()
    }
    Rectangle {
        Layout.fillWidth: true
        Layout.preferredHeight: 1
        color: StudioTheme.divider
    }
}
