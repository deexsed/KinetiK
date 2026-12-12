pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic as Controls
import QtQuick.Layouts
import KinetiK
import KinetiK.Studio

ColumnLayout {
    id: inspector
    required property StudioDocument document
    readonly property bool editing: health.activeFocus || debris.activeFocus
    property string editedId
    spacing: StudioTheme.gap

    function sync() {
        editedId = document.selectedId
        health.setValue(document.selectedSegmentHealth)
        debris.setValue(document.selectedSegmentDebrisCount)
    }

    function apply() {
        if (!applySegment.enabled)
            return
        if (document.setSelectedDestructibleSegment(editedId, health.editedValue(document.selectedSegmentHealth),
                                                    debris.editedValue(document.selectedSegmentDebrisCount)))
            sync()
    }

    Component.onCompleted: sync()
    Connections {
        target: inspector.document
        function onSelectionChanged() { inspector.sync() }
    }

    component CountField: NumericField {
        id: countField
        Layout.fillWidth: true
        inputMethodHints: Qt.ImhDigitsOnly
        validator: IntValidator {
            locale: countField.numberLocale.name
            bottom: countField.minimum
            top: countField.maximum
        }
        onAccepted: inspector.apply()
    }

    Rectangle {
        Layout.fillWidth: true
        Layout.preferredHeight: 1
        color: StudioTheme.divider
    }
    EditorButton {
        objectName: "addSegmentControl"
        visible: !inspector.document.hasSelectedDestructibleSegment
        text: qsTr("Make destructible")
        onClicked: inspector.document.setSelectedDestructibleSegment(inspector.editedId,
            inspector.document.selectedSegmentHealth, inspector.document.selectedSegmentDebrisCount)
    }
    ColumnLayout {
        visible: inspector.document.hasSelectedDestructibleSegment
        Layout.fillWidth: true
        spacing: StudioTheme.gap
        Controls.Label {
            text: qsTr("Destructible segment")
            font.weight: StudioTheme.sectionWeight
            font.pixelSize: StudioTheme.sectionPixelSize
        }
        GridLayout {
            Layout.fillWidth: true
            columns: 2
            rowSpacing: StudioTheme.compactGap
            columnSpacing: StudioTheme.gap
            Controls.Label { text: qsTr("Health") }
            CountField {
                id: health
                objectName: "segmentHealth"
                Accessible.name: qsTr("Segment health")
                minimum: 1
                maximum: inspector.document.maxSegmentHealth
            }
            Controls.Label { text: qsTr("Debris") }
            CountField {
                id: debris
                objectName: "segmentDebrisCount"
                Accessible.name: qsTr("Cosmetic debris count")
                minimum: 0
                maximum: inspector.document.maxSegmentDebris
            }
        }
        Controls.Label {
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            color: StudioTheme.textSecondary
            text: qsTr("Debris is visual only. Set 0 to disable it.")
        }
        RowLayout {
            spacing: StudioTheme.gap
            EditorButton {
                id: applySegment
                objectName: "applySegmentControl"
                text: qsTr("Apply")
                enabled: inspector.document.hasSelectedDestructibleSegment &&
                         health.readyToApply && debris.readyToApply && (health.edited || debris.edited)
                onClicked: inspector.apply()
            }
            EditorButton {
                objectName: "removeSegmentControl"
                text: qsTr("Remove")
                Accessible.name: qsTr("Remove destructible segment")
                onClicked: inspector.document.removeSelectedDestructibleSegment(inspector.editedId)
            }
        }
    }
}
