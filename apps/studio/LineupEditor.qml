pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic as Controls
import QtQuick.Dialogs as Dialogs
import QtQuick.Layouts
import KinetiK
import KinetiK.Studio

StudioWindow {
    id: editor
    objectName: "lineupEditor"
    required property StudioDocument scene
    readonly property var vehicle: draft.current
    property string pending: ""
    minimumWidth: 720
    minimumHeight: 440
    width: 840
    height: Math.min(700, Screen.desktopAvailableHeight - 80)
    modality: Qt.WindowModal
    title: qsTr("%1 · Vehicle lineup").arg(draft.fileName || qsTr("Untitled"))
           + (draft.dirty ? " *" : "")

    LineupDocument { id: draft; objectName: "lineupDraft" }

    function begin() {
        draft.reset(scene)
        show()
        requestActivate()
    }
    function perform(action: string) {
        pending = ""
        if (action === "new")
            draft.reset(scene)
        else if (action === "open")
            openFile.open()
        else if (action === "close")
            hide()
    }
    function request(action: string) {
        if (!draft.dirty) {
            perform(action)
            return
        }
        pending = action
        discard.open()
    }
    function saveAs(action: string) {
        pending = action
        saveFile.open()
    }
    function save(action: string) {
        if (!draft.url.toString().length)
            saveAs(action)
        else if (draft.save(draft.url))
            perform(action)
    }
    onClosing: function(event) {
        if (draft.dirty) {
            event.accepted = false
            request("close")
        }
    }
    Shortcut { sequences: [StandardKey.Save]; enabled: editor.active && draft.canSave && !discard.visible; onActivated: editor.save("") }

    component Section: Controls.Label {
        Layout.columnSpan: 4
        Layout.fillWidth: true
        Layout.topMargin: StudioTheme.gap
        color: StudioTheme.accent
        textFormat: Text.PlainText
        font.weight: StudioTheme.sectionWeight
        font.pixelSize: StudioTheme.sectionPixelSize
    }
    component Caption: Controls.Label {
        color: StudioTheme.textSecondary
        textFormat: Text.PlainText
    }
    component Choice: Controls.ComboBox {
        required property string field
        required property string label
        required property string selected
        Layout.fillWidth: true
        Layout.minimumWidth: 110
        Layout.preferredHeight: StudioTheme.controlHeight
        Accessible.name: label
        palette.dark: StudioTheme.textSecondary
        currentIndex: model.indexOf(selected)
        onActivated: draft.setField(field, currentText)
    }
    component Amount: Controls.SpinBox {
        required property string field
        required property string label
        Layout.fillWidth: true
        Layout.minimumWidth: 116
        Layout.preferredHeight: StudioTheme.controlHeight
        Accessible.name: label
        editable: true
        live: true
        onValueModified: draft.setField(field, value)
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: StudioTheme.panelPadding * 2
        spacing: StudioTheme.panelPadding
        RowLayout {
            spacing: StudioTheme.gap
            EditorButton { text: qsTr("From scene"); onClicked: editor.request("new") }
            EditorButton { text: qsTr("Open…"); onClicked: editor.request("open") }
            Item { Layout.fillWidth: true }
            EditorButton { text: qsTr("Save"); enabled: draft.canSave; onClicked: editor.save("") }
            EditorButton {
                objectName: "saveLineupAs"
                text: qsTr("Save as…")
                enabled: draft.canSave
                onClicked: editor.saveAs("")
            }
        }
        RowLayout {
            Layout.fillHeight: true
            spacing: StudioTheme.panelPadding * 2
            ColumnLayout {
                Layout.preferredWidth: Math.min(220, editor.width * 0.25)
                Layout.fillHeight: true
                Caption { text: qsTr("Vehicles  %1 / 16").arg(draft.names.length) }
                ListView {
                    id: vehicles
                    objectName: "lineupVehicles"
                    Layout.fillHeight: true
                    Layout.fillWidth: true
                    clip: true
                    model: draft.names
                    currentIndex: draft.row
                    keyNavigationEnabled: false
                    Keys.onUpPressed: draft.row--
                    Keys.onDownPressed: draft.row++
                    Controls.ScrollBar.vertical: Controls.ScrollBar {}
                    delegate: Controls.ItemDelegate {
                        required property string modelData
                        required property int index
                        width: vehicles.width
                        height: StudioTheme.rowHeight + StudioTheme.gap
                        Accessible.name: modelData
                        onClicked: draft.row = index
                        background: Rectangle {
                            color: parent.ListView.isCurrentItem ? StudioTheme.rowSelected
                                 : parent.hovered ? StudioTheme.rowHovered : StudioTheme.panelBackground
                        }
                        contentItem: Controls.Label {
                            elide: Text.ElideRight
                            textFormat: Text.PlainText
                            text: parent.modelData || qsTr("Unnamed")
                            verticalAlignment: Text.AlignVCenter
                        }
                    }
                }
                RowLayout {
                    EditorButton {
                        objectName: "addLineupVehicle"
                        text: qsTr("Add")
                        enabled: draft.canAdd
                        onClicked: draft.add()
                    }
                    EditorButton {
                        objectName: "removeLineupVehicle"
                        text: qsTr("Remove")
                        enabled: draft.names.length > 2
                        onClicked: draft.remove()
                    }
                }
            }
            Controls.ScrollView {
                id: form
                Layout.fillHeight: true
                Layout.fillWidth: true
                clip: true
                contentWidth: availableWidth
                Controls.ScrollBar.horizontal.policy: Controls.ScrollBar.AlwaysOff
                GridLayout {
                    width: form.availableWidth - 2 * StudioTheme.panelPadding
                    columns: 4
                    columnSpacing: StudioTheme.panelPadding
                    rowSpacing: StudioTheme.gap
                    Section { text: qsTr("Vehicle  ·  %1").arg(draft.role) }
                    Caption { text: qsTr("Name") }
                    RowLayout {
                        Layout.columnSpan: 3
                        Layout.fillWidth: true
                        InspectorField {
                            objectName: "lineupName"
                            Accessible.name: qsTr("Vehicle name")
                            Layout.fillWidth: true
                            text: editor.vehicle.name
                            onTextEdited: draft.setField("name", text)
                        }
                        Caption {
                            text: qsTr("%1 / 64 B").arg(draft.nameBytes)
                            color: draft.nameBytes > 64 ? StudioTheme.textError : StudioTheme.textSecondary
                        }
                    }
                    Caption { text: qsTr("Scene ID") }
                    Controls.ComboBox {
                        id: entity
                        objectName: "lineupEntity"
                        Accessible.name: qsTr("Dynamic body UUID")
                        palette.dark: StudioTheme.textSecondary
                        Layout.columnSpan: 3
                        Layout.fillWidth: true
                        Layout.preferredHeight: StudioTheme.controlHeight
                        model: draft.bodies
                        currentIndex: model.indexOf(editor.vehicle.entity)
                        enabled: draft.bodies.length > 0
                        displayText: editor.vehicle.entity || qsTr("Unassigned")
                        onActivated: draft.setField("entity", currentText)
                    }
                    Caption {
                        Layout.columnSpan: 4
                        Layout.fillWidth: true
                        wrapMode: Text.Wrap
                        visible: draft.bodies.length >= 2 && !draft.bodies.includes(editor.vehicle.entity)
                        text: qsTr("No matching dynamic body. Choose one from the current scene.")
                    }
                    Caption { text: qsTr("Drive") }
                    Choice {
                        field: "drive"; label: qsTr("Drive")
                        model: ["tracked", "wheeled"]; selected: editor.vehicle.drive
                    }
                    Caption { text: qsTr("Speed (m/s)") }
                    Amount {
                        objectName: "lineupSpeed"
                        field: "speed"; label: qsTr("Speed")
                        from: 4; to: 24; value: editor.vehicle.speed
                    }
                    Section { text: qsTr("Weapon") }
                    Caption { text: qsTr("Type") }
                    Choice {
                        objectName: "lineupWeapon"
                        field: "weapon.kind"; label: qsTr("Weapon type")
                        model: ["pulse", "guard"]; selected: editor.vehicle.weapon.kind
                    }
                    Caption { text: qsTr("Power") }
                    Amount {
                        field: "weapon.power"; label: qsTr("Power")
                        from: 1; to: 100; value: editor.vehicle.weapon.power
                    }
                    Caption { text: qsTr("Cooldown (ticks)") }
                    Amount {
                        field: "weapon.cooldown"; label: qsTr("Cooldown")
                        from: 5; to: 180; value: editor.vehicle.weapon.cooldown
                    }
                    Caption { text: qsTr("Reach (m)") }
                    Amount {
                        objectName: "lineupReach"
                        field: "weapon.reach"; label: qsTr("Reach")
                        from: 4; to: 40; value: editor.vehicle.weapon.reach
                    }
                    Section { text: qsTr("Equipment  ·  Incoming damage") }
                    Caption { text: qsTr("Operation") }
                    Choice {
                        field: "equipment.operation"; label: qsTr("Operation")
                        model: ["add", "multiply", "override"]; selected: editor.vehicle.equipment.operation
                    }
                    Caption { text: editor.vehicle.equipment.operation === "multiply" ? qsTr("Value (%)") : qsTr("Value (HP)") }
                    Amount {
                        field: "equipment.value"; label: qsTr("Modifier value")
                        from: editor.vehicle.equipment.operation === "add" ? -99 : 1
                        to: editor.vehicle.equipment.operation === "multiply" ? 200 : 100
                        value: editor.vehicle.equipment.value
                    }
                    Caption { text: qsTr("Priority") }
                    Amount {
                        field: "equipment.priority"; label: qsTr("Priority")
                        from: 0; to: 255; value: editor.vehicle.equipment.priority
                    }
                    Caption { text: qsTr("Ticks (0 = ∞)") }
                    Amount {
                        field: "equipment.duration"; label: qsTr("Duration in ticks")
                        from: 0; to: 3600; value: editor.vehicle.equipment.duration
                    }
                    Caption { text: qsTr("Removal") }
                    Choice {
                        field: "equipment.removal"; label: qsTr("Removal")
                        model: ["manual", "onDeath"]; selected: editor.vehicle.equipment.removal
                    }
                    Section { text: qsTr("Skin") }
                    Caption { text: qsTr("Paint") }
                    RowLayout {
                        Rectangle {
                            Layout.preferredWidth: StudioTheme.iconSize
                            Layout.preferredHeight: StudioTheme.iconSize
                            radius: StudioTheme.controlRadius
                            color: /^#[0-9a-fA-F]{6}$/.test(paint.text) ? paint.text : "transparent"
                            border.color: StudioTheme.controlBorder
                        }
                        InspectorField {
                            id: paint
                            objectName: "lineupPaint"
                            Layout.fillWidth: true
                            Layout.minimumWidth: 84
                            Accessible.name: qsTr("Paint in hex RGB")
                            text: editor.vehicle.skin.paint
                            maximumLength: 7
                            placeholderText: "#RRGGBB"
                            onTextEdited: draft.setField("skin.paint", text)
                        }
                    }
                    Caption { text: qsTr("Trail") }
                    Choice {
                        field: "skin.trail"; label: qsTr("Trail")
                        model: ["none", "spark", "dust"]; selected: editor.vehicle.skin.trail
                    }
                }
            }
        }
        Controls.Label {
            Layout.fillWidth: true
            color: draft.message.length ? StudioTheme.textError : StudioTheme.textSecondary
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            text: draft.message || qsTr("60 ticks = 1 second. Add copies the selected vehicle onto the next free body.")
        }
    }
    Dialogs.FileDialog {
        id: openFile
        title: qsTr("Open vehicle lineup")
        fileMode: Dialogs.FileDialog.OpenFile
        nameFilters: [qsTr("Vehicle lineups (*.lineup.json)")]
        onAccepted: draft.open(selectedFile)
    }
    Dialogs.FileDialog {
        id: saveFile
        title: qsTr("Save vehicle lineup")
        fileMode: Dialogs.FileDialog.SaveFile
        defaultSuffix: "lineup.json"
        nameFilters: [qsTr("Vehicle lineups (*.lineup.json)")]
        onAccepted: if (draft.save(selectedFile)) editor.perform(editor.pending)
    }
    Controls.Dialog {
        id: discard
        anchors.centerIn: parent
        title: qsTr("Save changes to this lineup?")
        modal: true
        standardButtons: Controls.Dialog.Discard | Controls.Dialog.Cancel | (draft.canSave ? Controls.Dialog.Save : 0)
        onAccepted: editor.save(editor.pending)
        onDiscarded: editor.perform(editor.pending)
    }
}
