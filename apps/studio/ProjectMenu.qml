pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic as Controls
import QtQuick.Dialogs as Dialogs
import QtQuick.Layouts
import KinetiK
import KinetiK.Studio

EditorButton {
    id: projects
    required property AssetBrowser assets
    readonly property bool modalOpen: menu.visible || location.visible || create.visible || openFile.visible
                                      || opening || failure.visible
    property bool opening: false
    signal requested(string action)
    signal activated()
    signal editLineup()

    objectName: "projectControl"
    text: qsTr("Project")
    enabled: !assets.busy
    onClicked: menu.open()

    // Main.qml runs the same save/discard flow as for changing scenes.
    function begin(action: string) {
        if (action === "newProject")
            location.open()
        else if (action === "openProject")
            openFile.open()
    }

    function showFailure(message: string) {
        failure.message = message
        failure.open()
    }

    function trackOperation(started: bool) {
        opening = started
        if (!started)
            showFailure(qsTr("Another asset operation is in progress. Try again when it finishes."))
    }

    Connections {
        target: projects.assets
        function onProjectOperationFinished(success: bool) {
            if (!projects.opening)
                return
            projects.opening = false
            if (success)
                projects.activated()
            else
                projects.showFailure(projects.assets.status)
        }
    }

    Controls.Menu {
        id: menu
        objectName: "projectMenu"
        y: projects.height
        Controls.MenuItem {
            objectName: "newProjectControl"
            text: qsTr("New project…")
            onTriggered: projects.requested("newProject")
        }
        Controls.MenuItem {
            objectName: "openProjectControl"
            text: qsTr("Open project…")
            onTriggered: projects.requested("openProject")
        }
        Controls.MenuSeparator {}
        Controls.MenuItem {
            objectName: "lineupControl"
            text: qsTr("Vehicle lineup…")
            onTriggered: projects.editLineup()
        }
    }
    Dialogs.FolderDialog {
        id: location
        objectName: "projectParentDialog"
        title: qsTr("Choose a parent folder for the new project")
        onAccepted: {
            folderName.clear()
            create.open()
        }
    }
    Controls.Dialog {
        id: create
        objectName: "createProjectDialog"
        parent: Controls.Overlay.overlay
        anchors.centerIn: parent
        modal: true
        title: qsTr("New project")
        width: Math.min(420, parent.width - 4 * StudioTheme.panelPadding)
        standardButtons: Controls.Dialog.Ok | Controls.Dialog.Cancel
        onOpened: {
            standardButton(Controls.Dialog.Ok).enabled = Qt.binding(() => folderName.acceptableInput)
            folderName.forceActiveFocus()
        }
        onAccepted: projects.trackOperation(projects.assets.createProject(location.selectedFolder, folderName.text))
        contentItem: ColumnLayout {
            spacing: StudioTheme.gap
            Controls.Label {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                textFormat: Text.PlainText
                text: qsTr("Create a new folder in %1").arg(location.selectedFolder.toString())
            }
            InspectorField {
                id: folderName
                objectName: "projectNameField"
                Layout.fillWidth: true
                Accessible.name: qsTr("Project folder name")
                placeholderText: qsTr("Project name")
                maximumLength: 255
                validator: RegularExpressionValidator {
                    regularExpression: /[^\\/:*?"<>|\x00-\x1F]*[^\\/:*?"<>|. \x00-\x1F]/
                }
                onAccepted: if (acceptableInput) create.accept()
            }
            Controls.Label {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                color: StudioTheme.textSecondary
                text: qsTr("The folder will contain project.kinproj, assets and maps.")
            }
        }
    }
    Dialogs.FileDialog {
        id: openFile
        objectName: "openProjectDialog"
        title: qsTr("Open project")
        fileMode: Dialogs.FileDialog.OpenFile
        nameFilters: [qsTr("KinetiK projects (*.kinproj)")]
        onAccepted: projects.trackOperation(projects.assets.openProject(selectedFile))
    }
    Controls.Popup {
        parent: Controls.Overlay.overlay
        anchors.centerIn: parent
        visible: projects.opening
        modal: true
        focus: true
        closePolicy: Controls.Popup.NoAutoClose
        contentItem: Controls.Label {
            textFormat: Text.PlainText
            text: projects.assets.status
        }
    }
    Controls.Dialog {
        id: failure
        property string message
        objectName: "projectErrorDialog"
        parent: Controls.Overlay.overlay
        anchors.centerIn: parent
        modal: true
        title: qsTr("Could not load project")
        width: Math.min(420, parent.width - 4 * StudioTheme.panelPadding)
        standardButtons: Controls.Dialog.Ok
        contentItem: Controls.Label {
            objectName: "projectErrorMessage"
            wrapMode: Text.Wrap
            textFormat: Text.PlainText
            text: failure.message
        }
    }
}
