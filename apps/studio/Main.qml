pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic as Controls
import QtQuick.Dialogs as Dialogs
import QtQuick.Layouts
import KinetiK

Controls.ApplicationWindow {
    id: studio

    required property StudioDocument document
    required property AssetBrowser assets
    property alias debugDraw: viewport.debugDraw
    property alias gridSnap: viewport.gridSnap
    property string pendingAction: ""
    property bool allowClose: false
    readonly property color panelColor: "#162940"
    readonly property color edgeColor: "#294258"
    readonly property color mutedText: "#A8BED1"
    readonly property string sceneTitle: document.fileName.length ? document.fileName : qsTr("Untitled")
    readonly property bool editingTransform: axisX.activeFocus || axisY.activeFocus || axisZ.activeFocus
                                             || boxX.activeFocus || boxY.activeFocus || boxZ.activeFocus
    readonly property bool documentModalOpen: discardDialog.visible || openDialog.visible || saveDialog.visible
                                               || assetFolderDialog.visible || importAssetDialog.visible
                                               || savePrefabDialog.visible || placePrefabDialog.visible || prefabMenu.visible
    readonly property string transformFieldPrefix: viewport.transformTool === VulkanViewport.Rotate ? "rotation"
                                                 : viewport.transformTool === VulkanViewport.Scale ? "scale" : "position"
    readonly property string transformFieldLabel: viewport.transformTool === VulkanViewport.Rotate ? qsTr("Local rotation (°)")
                                                : viewport.transformTool === VulkanViewport.Scale ? qsTr("Local scale") : qsTr("Local position (m)")
    visible: false
    title: qsTr("%1 · KinetiK Studio").arg(sceneTitle)
    color: "#101C2B"
    font.family: "Segoe UI"
    font.pixelSize: 13
    palette.window: "#101C2B"
    palette.windowText: "#EBF1F8"
    palette.text: "#EBF1F8"
    palette.buttonText: "#EBF1F8"
    palette.brightText: "#EBF1F8"
    palette.base: "#0F1F30"
    palette.alternateBase: "#172C41"
    palette.button: "#1E3650"
    palette.dark: "#20463F"
    palette.mid: "#487083"
    palette.highlight: "#55E3D5"
    palette.highlightedText: "#101C2B"
    palette.placeholderText: mutedText

    function performAction(action: string) {
        if (action === "new")
            document.newScene()
        else if (action === "open")
            openDialog.open()
        else if (action === "close") {
            allowClose = true
            close()
        }
    }

    function requestAction(action: string) {
        if (document.dirty) {
            pendingAction = action
            discardDialog.open()
        } else {
            performAction(action)
        }
    }

    function save(file: url, action: string) {
        if (document.saveScene(file))
            performAction(action)
    }

    function requestSave(action: string, chooseFile: bool) {
        if (chooseFile || document.url.toString().length === 0) {
            saveDialog.followingAction = action
            saveDialog.open()
        } else {
            save(document.url, action)
        }
    }

    function currentTransform(): vector3d {
        return viewport.transformTool === VulkanViewport.Rotate ? document.selectedRotationDegrees
             : viewport.transformTool === VulkanViewport.Scale ? document.selectedScale : document.selectedPosition
    }

    function syncTransform() {
        const value = currentTransform()
        axisX.setValue(value.x)
        axisY.setValue(value.y)
        axisZ.setValue(value.z)
    }

    function syncBox() {
        const value = document.selectedBoxHalfExtents
        boxX.setValue(value.x)
        boxY.setValue(value.y)
        boxZ.setValue(value.z)
    }

    function applyBox() {
        if (applyBoxControl.enabled) {
            const original = document.selectedBoxHalfExtents
            if (document.setSelectedBoxCollider(boxX.editedValue(original.x), boxY.editedValue(original.y),
                                                boxZ.editedValue(original.z)))
                syncBox()
        }
    }

    function applyTransform() {
        if (!applyTransformControl.enabled)
            return
        const value = currentTransform()
        const x = axisX.editedValue(value.x)
        const y = axisY.editedValue(value.y)
        const z = axisZ.editedValue(value.z)
        const applied = viewport.transformTool === VulkanViewport.Rotate ? document.setSelectedRotationDegrees(x, y, z)
                      : viewport.transformTool === VulkanViewport.Scale ? document.setSelectedScale(x, y, z)
                      : document.setSelectedPosition(x, y, z)
        if (applied)
            syncTransform()
    }

    onClosing: function(event) {
        if (document.dirty && !allowClose) {
            event.accepted = false
            requestAction("close")
        }
    }
    Component.onCompleted: {
        syncTransform()
        syncBox()
    }

    Connections {
        target: studio.document
        function onSelectionChanged() {
            studio.syncTransform()
            studio.syncBox()
            parentChoice.currentIndex = -1
        }
    }

    component EditorButton: Controls.Button {
        id: button
        hoverEnabled: true
        focusPolicy: Qt.StrongFocus
        padding: 5
        horizontalPadding: 9
        icon.width: 15
        icon.height: 15
        icon.color: button.enabled ? studio.palette.buttonText : studio.mutedText
        background: Rectangle {
            implicitWidth: 0
            implicitHeight: 29
            radius: 4
            color: !button.enabled ? "transparent" : button.down ? "#36516A" : button.checked ? "#254B47"
                   : button.hovered ? "#28445E" : studio.palette.button
            border.color: button.visualFocus || button.checked ? studio.palette.highlight : studio.edgeColor
            border.width: button.enabled ? (button.visualFocus ? 2 : 1) : 0
        }
    }

    component PanelTitle: Controls.Label {
        font.weight: Font.DemiBold
        font.pixelSize: 14
    }

    component WorkspaceTab: Controls.TabButton {
        id: tab
        padding: 6
        contentItem: Controls.Label {
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            text: tab.text
            color: tab.checked ? studio.palette.highlight : studio.palette.windowText
        }
        background: Rectangle {
            radius: 4
            color: tab.checked ? "#254B47" : tab.hovered ? "#233F58" : "transparent"
            border.color: studio.palette.highlight
            border.width: tab.visualFocus ? 1 : 0
        }
    }

    component CoordinateField: Controls.TextField {
        id: field
        property bool edited: false
        property bool boxField: false

        function setValue(value: real) {
            text = studio.document.hasSelectedTransform ? Number(value.toPrecision(7)).toString() : ""
            edited = false
        }
        function editedValue(original: real): real {
            return edited ? Number(text) : original
        }

        selectByMouse: true
        inputMethodHints: Qt.ImhFormattedNumbersOnly
        validator: DoubleValidator { locale: "C" }
        leftPadding: 8
        rightPadding: 8
        onTextEdited: edited = true
        onAccepted: boxField ? studio.applyBox() : studio.applyTransform()
        background: Rectangle {
            implicitHeight: 29
            radius: 4
            color: studio.palette.base
            border.color: field.activeFocus ? studio.palette.highlight : studio.edgeColor
        }
    }

    component HierarchyRow: Controls.ItemDelegate {
        id: row
        required property int index
        required property string entityId
        required property string displayName
        required property int depth

        objectName: "sceneEntityRow"
        width: hierarchy.width
        implicitHeight: 28
        leftPadding: 7 + Math.min(6, depth) * 11
        rightPadding: 7
        hoverEnabled: true
        text: displayName
        highlighted: studio.document.selectedId === entityId
        onClicked: {
            hierarchy.currentIndex = index
            studio.document.selectedId = entityId
        }
        contentItem: Controls.Label {
            text: row.text
            elide: Text.ElideRight
            verticalAlignment: Text.AlignVCenter
        }
        background: Rectangle {
            radius: 4
            color: row.highlighted ? "#25504D" : row.hovered ? "#233F58" : "transparent"
            border.width: row.visualFocus || (hierarchy.activeFocus && hierarchy.currentIndex === row.index) ? 1 : 0
            border.color: studio.palette.highlight
        }
    }

    header: Controls.ToolBar {
        padding: 8
        leftPadding: 12
        rightPadding: 12
        background: Rectangle {
            color: studio.panelColor
            Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: studio.edgeColor }
        }
        RowLayout {
            anchors.fill: parent
            spacing: 6
            Image {
                source: "qrc:/studio/branding/studio-dark.svg"
                fillMode: Image.PreserveAspectFit
                sourceSize.width: 108
                sourceSize.height: 35
                Layout.preferredWidth: 108
                Layout.preferredHeight: 35
                Layout.rightMargin: 6
            }
            EditorButton { objectName: "newSceneControl"; text: qsTr("New"); onClicked: studio.requestAction("new") }
            EditorButton { objectName: "openSceneControl"; text: qsTr("Open…"); onClicked: studio.requestAction("open") }
            EditorButton { objectName: "saveSceneControl"; text: qsTr("Save"); onClicked: studio.requestSave("", false) }
            Rectangle { Layout.preferredWidth: 1; Layout.preferredHeight: 20; color: studio.edgeColor }
            EditorButton {
                objectName: "undoControl"; text: qsTr("Undo")
                enabled: studio.document.canUndo
                onClicked: studio.document.undo()
            }
            EditorButton {
                objectName: "redoControl"; text: qsTr("Redo")
                enabled: studio.document.canRedo
                onClicked: studio.document.redo()
            }
            Item { Layout.fillWidth: true }
            EditorButton {
                objectName: "frameSelectionControl"
                text: qsTr("Frame")
                enabled: studio.assets.previewActive || studio.document.hasSelectedTransform
                onClicked: {
                    viewport.forceActiveFocus()
                    viewport.frameSelection()
                }
                Controls.ToolTip.visible: hovered
                Controls.ToolTip.text: qsTr("Frame selection (F)")
            }
            EditorButton {
                objectName: "gridSnapControl"
                text: qsTr("Snap 1 m")
                icon.source: "qrc:/studio/icons/snap.svg"
                checkable: true
                enabled: viewport.transformTool === VulkanViewport.Move
                checked: viewport.gridSnap
                onClicked: viewport.gridSnap = checked
                Controls.ToolTip.visible: hovered
                Controls.ToolTip.text: qsTr("Snap movement to metre marks along the dragged axis")
            }
            EditorButton {
                objectName: "guideControl"
                text: qsTr("Guides")
                icon.source: "qrc:/studio/icons/grid.svg"
                checkable: true
                checked: viewport.debugDraw
                onClicked: viewport.debugDraw = checked
                Controls.ToolTip.visible: hovered
                Controls.ToolTip.text: qsTr("Toggle viewport guides (F3)")
            }
        }
    }

    RowLayout {
        anchors.fill: parent
        spacing: 1
        Rectangle {
            Layout.preferredWidth: Math.min(220, studio.width * 0.225)
            Layout.fillHeight: true
            color: studio.panelColor
            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 10
                spacing: 8
                Controls.TabBar {
                    id: navigationTabs
                    Layout.fillWidth: true
                    WorkspaceTab { objectName: "hierarchyTab"; text: qsTr("Hierarchy") }
                    WorkspaceTab { objectName: "assetsTab"; text: qsTr("Assets") }
                }
                RowLayout {
                    visible: navigationTabs.currentIndex === 0
                    spacing: 5
                    EditorButton {
                        objectName: "createEntityControl"
                        text: qsTr("Add")
                        icon.source: "qrc:/studio/icons/entity.svg"
                        onClicked: studio.document.createEntity(false)
                    }
                    EditorButton {
                        objectName: "createChildControl"
                        text: qsTr("Child")
                        enabled: studio.document.hasSelectedTransform
                        onClicked: studio.document.createEntity(true)
                    }
                }
                ListView {
                    id: hierarchy
                    objectName: "sceneHierarchy"
                    visible: navigationTabs.currentIndex === 0
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    model: studio.document
                    activeFocusOnTab: true
                    keyNavigationEnabled: true
                    Keys.onReturnPressed: {
                        const row = currentItem as HierarchyRow
                        if (row)
                            studio.document.selectedId = row.entityId
                    }
                    Keys.onDeletePressed: if (studio.document.hasSelection) studio.document.deleteSelected()
                    Controls.ScrollBar.vertical: Controls.ScrollBar {}
                    delegate: HierarchyRow {}
                    Controls.Label {
                        anchors.fill: parent
                        anchors.margins: 6
                        visible: hierarchy.count === 0
                        text: qsTr("No entities")
                        color: studio.mutedText
                    }
                }
                RowLayout {
                    visible: navigationTabs.currentIndex === 0
                    spacing: 5
                    EditorButton {
                        objectName: "deleteEntityControl"
                        text: qsTr("Delete")
                        enabled: studio.document.hasSelection
                        onClicked: studio.document.deleteSelected()
                    }
                    EditorButton {
                        objectName: "prefabControl"
                        text: qsTr("Prefab")
                        onClicked: prefabMenu.open()
                        Controls.Menu {
                            id: prefabMenu
                            objectName: "prefabMenu"
                            y: -height
                            Controls.MenuItem {
                                text: qsTr("Save selection as prefab…")
                                enabled: studio.document.hasSelectedTransform
                                onTriggered: savePrefabDialog.open()
                            }
                            Controls.MenuItem {
                                text: qsTr("Place prefab…")
                                onTriggered: placePrefabDialog.open()
                            }
                        }
                    }
                }
                ColumnLayout {
                    objectName: "assetPanel"
                    visible: navigationTabs.currentIndex === 1
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    spacing: 6

                    RowLayout {
                        EditorButton {
                            objectName: "assetFolderControl"
                            text: qsTr("Folder…")
                            enabled: !studio.assets.busy
                            onClicked: assetFolderDialog.open()
                        }
                        EditorButton {
                            objectName: "refreshAssetsControl"
                            text: qsTr("Refresh")
                            enabled: studio.assets.rootPath.length > 0 && !studio.assets.busy
                            onClicked: studio.assets.refresh()
                        }
                    }
                    Controls.Label {
                        Layout.fillWidth: true
                        text: studio.assets.rootPath
                        visible: text.length > 0
                        elide: Text.ElideMiddle
                        color: studio.mutedText
                        Controls.ToolTip.visible: folderHover.hovered && truncated
                        Controls.ToolTip.text: text
                        HoverHandler { id: folderHover }
                    }
                    EditorButton {
                        objectName: "importGltfControl"
                        text: qsTr("Import glTF…")
                        enabled: studio.assets.rootPath.length > 0 && !studio.assets.busy
                        onClicked: importAssetDialog.open()
                    }
                    ListView {
                        id: assetList
                        objectName: "assetList"
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true
                        model: studio.assets
                        currentIndex: -1
                        activeFocusOnTab: true
                        keyNavigationEnabled: true
                        Accessible.name: qsTr("Registered assets")
                        Controls.ScrollBar.vertical: Controls.ScrollBar {}
                        delegate: Controls.ItemDelegate {
                            id: assetRow
                            required property int index
                            required property string assetPath
                            required property string assetId
                            width: assetList.width
                            implicitHeight: 28
                            text: assetPath
                            highlighted: ListView.isCurrentItem
                            onClicked: assetList.currentIndex = index
                            contentItem: Controls.Label {
                                text: assetRow.text
                                elide: Text.ElideMiddle
                                verticalAlignment: Text.AlignVCenter
                            }
                            background: Rectangle {
                                radius: 4
                                color: assetRow.highlighted ? "#25504D" : assetRow.hovered ? "#233F58" : "transparent"
                                border.color: studio.palette.highlight
                                border.width: assetRow.visualFocus ? 1 : 0
                            }
                            Controls.ToolTip.visible: hovered
                            Controls.ToolTip.text: assetPath
                        }
                    }
                    EditorButton {
                        objectName: "assetPreviewControl"
                        text: qsTr("Preview")
                        enabled: !studio.assets.busy &&
                                 (assetList.currentItem?.assetPath.toLowerCase().endsWith(".gltf") ?? false)
                        onClicked: studio.assets.previewGltf(assetList.currentItem.assetId)
                    }
                    EditorButton {
                        objectName: "assignMeshControl"
                        text: qsTr("Assign mesh")
                        enabled: studio.document.hasSelectedTransform && !studio.assets.busy &&
                                 (assetList.currentItem?.assetPath.toLowerCase().endsWith(".gltf") ?? false)
                        onClicked: {
                            if (studio.document.setSelectedMeshAsset(assetList.currentItem.assetId))
                                studio.assets.clearPreview()
                        }
                    }
                    Controls.TextField {
                        readonly property string selectedAssetId: assetList.currentItem?.assetId ?? ""
                        Layout.fillWidth: true
                        visible: text.length > 0
                        readOnly: true
                        selectByMouse: true
                        text: selectedAssetId
                        Accessible.name: qsTr("Selected asset UUID")
                    }
                    Controls.Label {
                        Layout.fillWidth: true
                        text: studio.assets.status || qsTr("Choose the folder that contains your assets.")
                        wrapMode: Text.Wrap
                        maximumLineCount: 4
                        elide: Text.ElideRight
                        color: studio.mutedText
                        Controls.ToolTip.visible: assetStatusHover.hovered && truncated
                        Controls.ToolTip.text: text
                        HoverHandler { id: assetStatusHover }
                    }
                }
            }
        }

        VulkanViewport {
            id: viewport
            objectName: "vulkanViewport"
            document: studio.document
            Layout.fillWidth: true
            Layout.fillHeight: true
            focus: true
            onTransformToolChanged: studio.syncTransform()
            Keys.onEscapePressed: {
                if (!viewport.cancelTransform())
                    studio.document.selectedId = ""
            }
            Keys.onPressed: event => {
                if (event.isAutoRepeat)
                    return
                if (event.key === Qt.Key_F3) {
                    viewport.debugDraw = !viewport.debugDraw
                    event.accepted = true
                } else if (event.key === Qt.Key_F) {
                    viewport.frameSelection()
                    event.accepted = true
                } else if (event.key === Qt.Key_Home) {
                    viewport.resetCamera()
                    event.accepted = true
                } else if (event.modifiers === Qt.NoModifier) {
                    if (event.key === Qt.Key_W)
                        viewport.transformTool = VulkanViewport.Move
                    else if (event.key === Qt.Key_E)
                        viewport.transformTool = VulkanViewport.Rotate
                    else if (event.key === Qt.Key_R)
                        viewport.transformTool = VulkanViewport.Scale
                    else
                        return
                    event.accepted = true
                }
            }
            TapHandler { onTapped: viewport.forceActiveFocus() }
            Controls.ButtonGroup { id: transformTools }
            Row {
                anchors.top: parent.top
                anchors.left: parent.left
                anchors.margins: 8
                spacing: 4
                EditorButton {
                    objectName: "closeAssetPreviewControl"
                    visible: studio.assets.previewActive
                    enabled: !studio.assets.busy
                    text: qsTr("Back to scene")
                    onClicked: {
                        studio.assets.clearPreview()
                        viewport.forceActiveFocus()
                    }
                }
                EditorButton {
                    visible: !studio.assets.previewActive
                    objectName: "moveToolControl"
                    text: qsTr("Move")
                    icon.source: "qrc:/studio/icons/translate.svg"
                    checkable: true
                    Controls.ButtonGroup.group: transformTools
                    checked: viewport.transformTool === VulkanViewport.Move
                    onClicked: {
                        viewport.transformTool = VulkanViewport.Move
                        viewport.forceActiveFocus()
                    }
                    Controls.ToolTip.visible: hovered
                    Controls.ToolTip.text: qsTr("Move along a world axis (W)")
                }
                EditorButton {
                    visible: !studio.assets.previewActive
                    objectName: "rotateToolControl"
                    text: qsTr("Rotate")
                    icon.source: "qrc:/studio/icons/rotate.svg"
                    checkable: true
                    Controls.ButtonGroup.group: transformTools
                    checked: viewport.transformTool === VulkanViewport.Rotate
                    onClicked: {
                        viewport.transformTool = VulkanViewport.Rotate
                        viewport.forceActiveFocus()
                    }
                    Controls.ToolTip.visible: hovered
                    Controls.ToolTip.text: qsTr("Rotate around a local axis (E)")
                }
                EditorButton {
                    visible: !studio.assets.previewActive
                    objectName: "scaleToolControl"
                    text: qsTr("Scale")
                    icon.source: "qrc:/studio/icons/scale.svg"
                    checkable: true
                    Controls.ButtonGroup.group: transformTools
                    checked: viewport.transformTool === VulkanViewport.Scale
                    onClicked: {
                        viewport.transformTool = VulkanViewport.Scale
                        viewport.forceActiveFocus()
                    }
                    Controls.ToolTip.visible: hovered
                    Controls.ToolTip.text: qsTr("Scale along a local axis (R)")
                }
            }
        }

        Rectangle {
            Layout.preferredWidth: Math.min(222, studio.width * 0.265)
            Layout.fillHeight: true
            color: studio.panelColor
            Controls.ScrollView {
                id: inspector
                anchors.fill: parent
                anchors.margins: 10
                contentWidth: availableWidth
                clip: true
                ColumnLayout {
                    width: inspector.availableWidth
                    spacing: 7
                    PanelTitle { text: qsTr("Inspector") }
                    Controls.Label {
                        visible: !studio.document.hasSelection
                        text: qsTr("Select an entity")
                        color: studio.mutedText
                    }
                    Controls.Label {
                        visible: studio.document.selectedMeshAsset.length > 0
                        Layout.fillWidth: true
                        text: qsTr("Mesh · %1").arg(studio.document.selectedMeshAsset)
                        elide: Text.ElideMiddle
                        Controls.ToolTip.visible: meshHover.hovered
                        Controls.ToolTip.text: studio.document.selectedMeshAsset
                        HoverHandler { id: meshHover }
                    }
                    EditorButton {
                        visible: studio.document.selectedMeshAsset.length > 0
                        text: qsTr("Remove mesh")
                        onClicked: studio.document.setSelectedMeshAsset("")
                    }
                    Controls.Label {
                        visible: studio.document.hasSelection
                        Layout.fillWidth: true
                        elide: Text.ElideMiddle
                        text: studio.document.selectedId
                        color: studio.mutedText
                        font.pixelSize: 11
                        Controls.ToolTip.visible: uuidHover.hovered
                        Controls.ToolTip.text: text
                        HoverHandler { id: uuidHover }
                    }
                    Controls.Label {
                        visible: studio.document.hasSelection && !studio.document.hasSelectedTransform
                        text: qsTr("No transform")
                        color: studio.mutedText
                    }
                    Controls.Label { visible: studio.document.hasSelectedTransform; text: studio.transformFieldLabel }
                    GridLayout {
                        visible: studio.document.hasSelectedTransform
                        Layout.fillWidth: true
                        columns: 2
                        columnSpacing: 8
                        rowSpacing: 4
                        Controls.Label { text: "X"; color: "#F79391" }
                        CoordinateField { id: axisX; objectName: studio.transformFieldPrefix + "X"; Layout.fillWidth: true; Accessible.name: qsTr("%1, X").arg(studio.transformFieldLabel) }
                        Controls.Label { text: "Y"; color: "#86D9AB" }
                        CoordinateField { id: axisY; objectName: studio.transformFieldPrefix + "Y"; Layout.fillWidth: true; Accessible.name: qsTr("%1, Y").arg(studio.transformFieldLabel) }
                        Controls.Label { text: "Z"; color: "#91BDF2" }
                        CoordinateField { id: axisZ; objectName: studio.transformFieldPrefix + "Z"; Layout.fillWidth: true; Accessible.name: qsTr("%1, Z").arg(studio.transformFieldLabel) }
                    }
                    EditorButton {
                        id: applyTransformControl
                        objectName: viewport.transformTool === VulkanViewport.Rotate ? "applyRotationControl"
                                  : viewport.transformTool === VulkanViewport.Scale ? "applyScaleControl" : "applyPositionControl"
                        visible: studio.document.hasSelectedTransform
                        enabled: visible && axisX.acceptableInput && axisY.acceptableInput && axisZ.acceptableInput
                                 && (axisX.edited || axisY.edited || axisZ.edited)
                        text: viewport.transformTool === VulkanViewport.Rotate ? qsTr("Apply rotation")
                            : viewport.transformTool === VulkanViewport.Scale ? qsTr("Apply scale") : qsTr("Apply position")
                        onClicked: studio.applyTransform()
                    }
                    Rectangle { visible: studio.document.hasSelectedTransform; Layout.fillWidth: true; Layout.preferredHeight: 1; color: studio.edgeColor }
                    Controls.Label {
                        visible: studio.document.hasSelectedTransform
                        Layout.fillWidth: true
                        elide: Text.ElideRight
                        text: studio.document.selectedParentId.length ? qsTr("Parent · %1").arg(studio.document.selectedParentId)
                                                                     : qsTr("Parent · Scene root")
                    }
                    Controls.ComboBox {
                        id: parentChoice
                        objectName: "parentEntityControl"
                        visible: studio.document.hasSelectedTransform
                        enabled: count > 1
                        Layout.fillWidth: true
                        model: studio.document
                        textRole: "displayName"
                        valueRole: "entityId"
                        currentIndex: -1
                        displayText: currentIndex < 0 ? qsTr("Choose parent…") : currentText
                        Accessible.name: qsTr("New parent entity")
                    }
                    RowLayout {
                        visible: studio.document.hasSelectedTransform
                        spacing: 5
                        EditorButton {
                            objectName: "applyParentControl"
                            text: qsTr("Reparent")
                            enabled: parentChoice.currentIndex >= 0 && parentChoice.currentValue !== studio.document.selectedId
                                     && parentChoice.currentValue !== studio.document.selectedParentId
                            onClicked: {
                                if (studio.document.reparentSelected(parentChoice.currentValue))
                                    parentChoice.currentIndex = -1
                            }
                        }
                        EditorButton {
                            objectName: "clearParentControl"
                            text: qsTr("Make root")
                            enabled: studio.document.selectedParentId.length > 0
                            onClicked: studio.document.reparentSelected("")
                        }
                    }
                    Rectangle { visible: studio.document.hasSelectedTransform; Layout.fillWidth: true; Layout.preferredHeight: 1; color: studio.edgeColor }
                    EditorButton {
                        objectName: "addBoxColliderControl"
                        visible: studio.document.hasSelectedTransform && !studio.document.hasSelectedBoxCollider
                        text: qsTr("Add box collider")
                        onClicked: studio.document.setSelectedBoxCollider(0.5, 0.5, 0.5)
                    }
                    Controls.Label {
                        visible: studio.document.hasSelectedBoxCollider
                        text: qsTr("Box half-extents (m)")
                    }
                    GridLayout {
                        visible: studio.document.hasSelectedBoxCollider
                        Layout.fillWidth: true
                        columns: 2
                        Controls.Label { text: "X"; color: "#F79391" }
                        CoordinateField { id: boxX; boxField: true; Layout.fillWidth: true; Accessible.name: qsTr("Box half-extent, X") }
                        Controls.Label { text: "Y"; color: "#86D9AB" }
                        CoordinateField { id: boxY; boxField: true; Layout.fillWidth: true; Accessible.name: qsTr("Box half-extent, Y") }
                        Controls.Label { text: "Z"; color: "#91BDF2" }
                        CoordinateField { id: boxZ; boxField: true; Layout.fillWidth: true; Accessible.name: qsTr("Box half-extent, Z") }
                    }
                    RowLayout {
                        visible: studio.document.hasSelectedBoxCollider
                        EditorButton {
                            id: applyBoxControl
                            text: qsTr("Apply")
                            enabled: parent.visible && boxX.acceptableInput && boxY.acceptableInput && boxZ.acceptableInput
                                     && (boxX.edited || boxY.edited || boxZ.edited)
                            onClicked: studio.applyBox()
                        }
                        EditorButton {
                            text: qsTr("Remove box")
                            onClicked: studio.document.removeSelectedBoxCollider()
                        }
                    }
                }
            }
        }
    }

    footer: Controls.ToolBar {
        padding: 6
        leftPadding: 12
        rightPadding: 12
        background: Rectangle { color: studio.panelColor }
        RowLayout {
            anchors.fill: parent
            Controls.Label {
                text: studio.sceneTitle + (studio.document.dirty ? qsTr(" · Unsaved") : "")
                color: studio.document.dirty ? studio.palette.highlight : studio.mutedText
                Layout.maximumWidth: studio.width * 0.3
                elide: Text.ElideRight
            }
            Controls.Label {
                Layout.fillWidth: true
                text: studio.document.errorMessage || studio.assets.sceneAssetError
                horizontalAlignment: Text.AlignRight
                elide: Text.ElideRight
                color: "#FFB2AD"
                Controls.ToolTip.visible: errorHover.hovered && text.length > 0
                Controls.ToolTip.text: text
                HoverHandler { id: errorHover }
            }
        }
    }

    Shortcut { sequences: [StandardKey.New]; enabled: !studio.documentModalOpen; onActivated: studio.requestAction("new") }
    Shortcut { sequences: [StandardKey.Open]; enabled: !studio.documentModalOpen; onActivated: studio.requestAction("open") }
    Shortcut { sequences: [StandardKey.Save]; enabled: !studio.documentModalOpen; onActivated: studio.requestSave("", false) }
    Shortcut { sequences: [StandardKey.SaveAs]; enabled: !studio.documentModalOpen; onActivated: studio.requestSave("", true) }
    Shortcut {
        sequences: [StandardKey.Undo]
        enabled: studio.document.canUndo && !studio.editingTransform && !studio.documentModalOpen
        onActivated: studio.document.undo()
    }
    Shortcut {
        sequences: [StandardKey.Redo]
        enabled: studio.document.canRedo && !studio.editingTransform && !studio.documentModalOpen
        onActivated: studio.document.redo()
    }

    Dialogs.FileDialog {
        id: importAssetDialog
        title: qsTr("Import glTF from the asset folder")
        currentFolder: studio.assets.root
        fileMode: Dialogs.FileDialog.OpenFile
        nameFilters: [qsTr("glTF models (*.gltf)")]
        onAccepted: studio.assets.importGltf(selectedFile)
    }
    Dialogs.FolderDialog {
        id: assetFolderDialog
        title: qsTr("Choose the source asset folder")
        currentFolder: studio.assets.root
        onAccepted: studio.assets.openRoot(selectedFolder)
    }
    Dialogs.FileDialog {
        id: savePrefabDialog
        title: qsTr("Save selection as prefab")
        fileMode: Dialogs.FileDialog.SaveFile
        defaultSuffix: "prefab.json"
        nameFilters: [qsTr("Prefab files (*.prefab.json)")]
        onAccepted: studio.document.savePrefab(selectedFile)
    }
    Dialogs.FileDialog {
        id: placePrefabDialog
        title: qsTr("Place prefab")
        fileMode: Dialogs.FileDialog.OpenFile
        nameFilters: [qsTr("Prefab files (*.prefab.json)")]
        onAccepted: studio.document.placePrefab(selectedFile)
    }
    Dialogs.FileDialog {
        id: openDialog
        objectName: "openSceneDialog"
        title: qsTr("Open scene")
        fileMode: Dialogs.FileDialog.OpenFile
        nameFilters: [qsTr("Scene files (*.json)")]
        onAccepted: studio.document.openScene(selectedFile)
    }
    Dialogs.FileDialog {
        id: saveDialog
        objectName: "saveSceneDialog"
        property string followingAction: ""
        title: qsTr("Save scene")
        fileMode: Dialogs.FileDialog.SaveFile
        defaultSuffix: "json"
        nameFilters: [qsTr("Scene files (*.json)")]
        onAccepted: studio.save(selectedFile, followingAction)
    }
    Controls.Dialog {
        id: discardDialog
        objectName: "discardSceneDialog"
        anchors.centerIn: parent
        implicitWidth: Math.min(420, studio.width - 32)
        title: qsTr("Unsaved changes")
        modal: true
        standardButtons: Controls.Dialog.Save | Controls.Dialog.Discard | Controls.Dialog.Cancel
        contentItem: Controls.Label {
            text: qsTr("Save the scene before continuing?")
            wrapMode: Text.Wrap
            padding: 8
        }
        onAccepted: studio.requestSave(studio.pendingAction, false)
        onDiscarded: {
            close()
            studio.performAction(studio.pendingAction)
        }
    }
}
