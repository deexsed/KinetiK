pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic as Controls
import QtQuick.Layouts
import KinetiK
import KinetiK.Studio

ColumnLayout {
    id: inspector
    required property StudioDocument document
    readonly property bool editing: mass.activeFocus || friction.activeFocus || restitution.activeFocus
    readonly property bool isRoot: document.selectedParentId.length === 0
    readonly property bool canMove: isRoot && !document.hasSelectedDestructibleSegment
    readonly property bool dynamicBody: motion.currentIndex === StudioDocument.DynamicBody
    property string editedId
    spacing: StudioTheme.gap

    function sync() {
        editedId = document.selectedId
        motion.currentIndex = document.selectedBodyMotion
        mass.setValue(document.selectedBodyMassKg)
        friction.setValue(document.selectedBodyFriction)
        restitution.setValue(document.selectedBodyRestitution)
        continuous.checked = document.selectedBodyContinuous
    }

    function apply() {
        if (!applyBody.enabled)
            return
        if (document.setSelectedRigidBody(editedId, motion.currentIndex,
                dynamicBody ? mass.editedValue(document.selectedBodyMassKg) : document.selectedBodyMassKg,
                friction.editedValue(document.selectedBodyFriction),
                restitution.editedValue(document.selectedBodyRestitution),
                dynamicBody ? continuous.checked : document.selectedBodyContinuous))
            sync()
    }

    Component.onCompleted: sync()
    Connections {
        target: inspector.document
        function onSelectionChanged() { inspector.sync() }
    }

    Rectangle {
        Layout.fillWidth: true
        Layout.preferredHeight: 1
        color: StudioTheme.divider
    }
    EditorButton {
        objectName: "addRigidBodyControl"
        visible: !inspector.document.hasSelectedRigidBody
        text: qsTr("Add rigid body")
        onClicked: inspector.document.setSelectedRigidBody(inspector.editedId,
            inspector.canMove ? StudioDocument.DynamicBody : StudioDocument.StaticBody,
            inspector.document.selectedBodyMassKg, inspector.document.selectedBodyFriction,
            inspector.document.selectedBodyRestitution, inspector.document.selectedBodyContinuous)
    }
    Controls.Label {
        Layout.fillWidth: true
        visible: !inspector.document.hasSelectedRigidBody || !inspector.canMove
        color: StudioTheme.textSecondary
        wrapMode: Text.Wrap
        text: inspector.document.hasSelectedDestructibleSegment ? qsTr("Destructible segments must stay static.")
            : inspector.isRoot ? qsTr("Colliders without a body are static.") : qsTr("Use Make root to enable motion.")
    }
    ColumnLayout {
        visible: inspector.document.hasSelectedRigidBody
        Layout.fillWidth: true
        spacing: StudioTheme.gap
        Controls.Label {
            text: qsTr("Rigid body")
            font.weight: StudioTheme.sectionWeight
            font.pixelSize: StudioTheme.sectionPixelSize
        }
        Controls.ComboBox {
            id: motion
            objectName: "bodyMotionControl"
            palette.dark: StudioTheme.textSecondary
            Layout.fillWidth: true
            Accessible.name: qsTr("Body motion")
            enabled: inspector.canMove
            model: [qsTr("Static"), qsTr("Dynamic"), qsTr("Kinematic")]
        }
        GridLayout {
            Layout.fillWidth: true
            columns: 2
            rowSpacing: StudioTheme.compactGap
            columnSpacing: StudioTheme.gap
            Controls.Label { visible: inspector.dynamicBody; text: qsTr("Mass (kg)") }
            NumericField {
                id: mass
                objectName: "bodyMassKg"
                visible: inspector.dynamicBody
                Layout.fillWidth: true
                Accessible.name: qsTr("Mass in kilograms")
                minimum: inspector.document.minBodyMassKg
                maximum: inspector.document.maxBodyMassKg
                onAccepted: inspector.apply()
            }
            Controls.Label { text: qsTr("Friction") }
            NumericField {
                id: friction
                objectName: "bodyFriction"
                Layout.fillWidth: true
                Accessible.name: qsTr("Friction")
                minimum: 0
                maximum: inspector.document.maxBodyFriction
                onAccepted: inspector.apply()
            }
            Controls.Label { text: qsTr("Restitution") }
            NumericField {
                id: restitution
                objectName: "bodyRestitution"
                Layout.fillWidth: true
                Accessible.name: qsTr("Restitution")
                minimum: 0
                maximum: 1
                onAccepted: inspector.apply()
            }
        }
        Controls.CheckBox {
            id: continuous
            objectName: "bodyContinuousControl"
            visible: inspector.dynamicBody
            text: qsTr("Continuous collision")
        }
        RowLayout {
            spacing: StudioTheme.gap
            EditorButton {
                id: applyBody
                objectName: "applyRigidBodyControl"
                text: qsTr("Apply")
                enabled: inspector.document.hasSelectedRigidBody && motion.currentIndex >= 0
                    && (!inspector.dynamicBody || mass.readyToApply) && friction.readyToApply && restitution.readyToApply
                    && (motion.currentIndex !== inspector.document.selectedBodyMotion
                        || (inspector.dynamicBody && (mass.edited || continuous.checked !== inspector.document.selectedBodyContinuous))
                        || friction.edited || restitution.edited)
                onClicked: inspector.apply()
            }
            EditorButton {
                objectName: "removeRigidBodyControl"
                text: qsTr("Remove body")
                onClicked: inspector.document.removeSelectedRigidBody(inspector.editedId)
            }
        }
    }
}
