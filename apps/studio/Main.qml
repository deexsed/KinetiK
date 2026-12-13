pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic as Controls
import QtQuick.Dialogs as Dialogs
import QtQuick.Layouts
import KinetiK
import KinetiK.Studio

Controls.ApplicationWindow {
    id: studio

    required property StudioDocument document
    required property AssetBrowser assets
    required property list<color> finishColors
    property alias debugDraw: viewport.debugDraw
    property alias gridSnap: viewport.gridSnap
    property string pendingAction: ""
    property bool projectDiscardApproved: false
    property bool allowClose: false
    readonly property color panelColor: StudioTheme.panelBackground
    readonly property color edgeColor: StudioTheme.divider
    readonly property color mutedText: StudioTheme.textSecondary
    readonly property string sceneTitle: document.fileName.length ? document.fileName : qsTr("Untitled")
    readonly property bool editingField: axisX.activeFocus || axisY.activeFocus || axisZ.activeFocus
                                         || boxX.activeFocus || boxY.activeFocus || boxZ.activeFocus
                                         || bodyInspector.editing || segmentInspector.editing || entityNameField.activeFocus
    readonly property bool documentModalOpen: discardDialog.visible || openDialog.visible || saveDialog.visible
                                               || projects.modalOpen
                                               || assetFolderDialog.visible || importAssetDialog.visible
                                               || savePrefabDialog.visible || placePrefabDialog.visible || prefabMenu.visible
    readonly property bool playing: document.playing
    readonly property bool editShortcutsEnabled: !playing && !documentModalOpen
    readonly property string transformFieldPrefix: viewport.transformTool === VulkanViewport.Rotate ? "rotation"
                                                 : viewport.transformTool === VulkanViewport.Scale ? "scale" : "position"
    readonly property string transformFieldLabel: viewport.transformTool === VulkanViewport.Rotate ? qsTr("Local rotation (°)")
                                                : viewport.transformTool === VulkanViewport.Scale ? qsTr("Local scale") : qsTr("Local position (m)")
    visible: false
    title: assets.projectName.length ? qsTr("%1 · %2 · KinetiK Studio").arg(sceneTitle).arg(assets.projectName)
                                     : qsTr("%1 · KinetiK Studio").arg(sceneTitle)
    color: StudioTheme.windowBackground
    font.family: StudioTheme.fontFamily
    font.pixelSize: StudioTheme.bodyPixelSize
    palette.window: StudioTheme.windowBackground
    palette.windowText: StudioTheme.textPrimary
    palette.text: StudioTheme.textPrimary
    palette.buttonText: StudioTheme.textPrimary
    palette.brightText: StudioTheme.textPrimary
    palette.base: StudioTheme.inputBackground
    palette.alternateBase: StudioTheme.alternateBackground
    palette.button: StudioTheme.buttonBackground
    palette.dark: StudioTheme.paletteDark
    palette.mid: StudioTheme.paletteMid
    palette.highlight: StudioTheme.accent
    palette.highlightedText: StudioTheme.textOnAccent
    palette.placeholderText: mutedText

    function performAction(action: string) {
        if (action === "new")
            document.newScene()
        else if (action === "newProject" || action === "openProject") {
            // Discard covers only the changes reviewed before choosing a project.
            projectDiscardApproved = document.dirty
            viewport.cancelTransform()
            projects.begin(action)
        } else if (action === "open") {
            if (assets.mapsFolder.toString().length)
                openDialog.currentFolder = assets.mapsFolder
            openDialog.open()
        } else if (action === "close") {
            allowClose = true
            close()
        }
    }

    function requestAction(action: string) {
        if (!entityNameField.commitName())
            return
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
        if (!entityNameField.commitName())
            return
        if (chooseFile || document.url.toString().length === 0) {
            saveDialog.followingAction = action
            if (assets.mapsFolder.toString().length)
                saveDialog.currentFolder = assets.mapsFolder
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
        if (projects.modalOpen) {
            event.accepted = false
            return
        }
        if (playing && !document.stop()) {
            event.accepted = false
            return
        }
        if (!allowClose) {
            if (!entityNameField.commitName()) {
                event.accepted = false
            } else if (document.dirty) {
                event.accepted = false
                requestAction("close")
            }
        }
    }
    onPlayingChanged: {
        if (playing)
            viewport.cancelTransform()
        viewport.forceActiveFocus()
    }
    Component.onCompleted: {
        syncTransform()
        syncBox()
    }

    Connections {
        target: studio.document
        function onDocumentStateChanged() {
            studio.projectDiscardApproved = false
            if (projects.opening)
                studio.assets.cancelProjectSwitch()
        }
        function onSelectionChanged() {
            studio.syncTransform()
            studio.syncBox()
            parentChoice.currentIndex = -1
        }
    }

    component PanelTitle: Controls.Label {
        font.weight: StudioTheme.sectionWeight
        font.pixelSize: StudioTheme.sectionPixelSize
    }

    component PlainLabel: Controls.Label {
        textFormat: Text.PlainText
    }

    component PlainToolTip: Controls.ToolTip {
        id: tip
        contentItem: PlainLabel {
            text: tip.text
            font: tip.font
            wrapMode: Text.Wrap
            color: tip.palette.toolTipText
        }
    }

    component WorkspaceTab: Controls.TabButton {
        id: tab
        padding: StudioTheme.gap
        contentItem: Controls.Label {
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            text: tab.text
            color: tab.checked ? studio.palette.highlight : studio.palette.windowText
        }
        background: Rectangle {
            radius: StudioTheme.controlRadius
            color: tab.checked ? StudioTheme.buttonSelected : tab.hovered ? StudioTheme.rowHovered : "transparent"
            border.color: studio.palette.highlight
            border.width: tab.visualFocus ? 1 : 0
        }
    }

    component CoordinateField: NumericField {
        property bool boxField: false
        available: boxField ? studio.document.hasSelectedBoxCollider : studio.document.hasSelectedTransform
        angleField: !boxField && viewport.transformTool === VulkanViewport.Rotate
        positive: boxField
        onAccepted: boxField ? studio.applyBox() : studio.applyTransform()
    }

    component HierarchyRow: Controls.ItemDelegate {
        id: row
        required property int index
        required property string entityId
        required property string displayName
        required property int depth

        objectName: "sceneEntityRow"
        width: hierarchy.width
        implicitHeight: StudioTheme.rowHeight
        leftPadding: 7 + Math.min(6, depth) * 11
        rightPadding: 7
        hoverEnabled: true
        text: displayName
        highlighted: studio.document.selectedId === entityId
        onClicked: {
            studio.document.selectedId = entityId
            hierarchy.forceActiveFocus()
        }
        contentItem: PlainLabel {
            objectName: "hierarchyNameLabel"
            text: row.text
            elide: Text.ElideRight
            verticalAlignment: Text.AlignVCenter
        }
        background: Rectangle {
            radius: StudioTheme.controlRadius
            color: row.highlighted ? StudioTheme.rowSelected : row.hovered ? StudioTheme.rowHovered : "transparent"
            border.width: row.visualFocus || (hierarchy.activeFocus && hierarchy.currentIndex === row.index) ? 1 : 0
            border.color: studio.palette.highlight
        }
    }

    header: Controls.ToolBar {
        enabled: !projects.opening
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
                visible: studio.width >= 900
                source: "qrc:/studio/branding/studio-dark.svg"
                fillMode: Image.PreserveAspectFit
                sourceSize.width: 108
                sourceSize.height: 35
                Layout.preferredWidth: 108
                Layout.preferredHeight: 35
                Layout.rightMargin: 6
            }
            RowLayout {
                visible: !studio.playing
                enabled: visible
                spacing: StudioTheme.gap
                ProjectMenu {
                    id: projects
                    assets: studio.assets
                    onRequested: action => studio.requestAction(action)
                    onActivated: {
                        if (studio.projectDiscardApproved)
                            studio.document.newScene()
                        else
                            studio.requestAction("new")
                    }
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
            }
            Item { Layout.fillWidth: true }
            PlayControls {
                document: studio.document
                enabled: !studio.documentModalOpen
                canStart: !studio.assets.busy && !studio.assets.previewActive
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
                visible: !studio.playing
                enabled: visible && viewport.transformTool === VulkanViewport.Move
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
        enabled: !projects.opening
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
                    visible: !studio.playing
                    enabled: visible
                    Layout.fillWidth: true
                    WorkspaceTab { objectName: "hierarchyTab"; text: qsTr("Hierarchy") }
                    WorkspaceTab { objectName: "assetsTab"; text: qsTr("Assets") }
                }
                PanelTitle { visible: studio.playing; text: qsTr("Hierarchy") }
                RowLayout {
                    visible: !studio.playing && navigationTabs.currentIndex === 0
                    enabled: visible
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
                    visible: studio.playing || navigationTabs.currentIndex === 0
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    model: studio.document
                    activeFocusOnTab: true
                    keyNavigationEnabled: false
                    currentIndex: studio.document.selectedRow
                    Keys.onUpPressed: {
                        const selected = studio.document.selectedRow
                        studio.document.selectRow(selected < 0 ? count - 1 : Math.max(0, selected - 1))
                    }
                    Keys.onDownPressed: studio.document.selectRow(Math.min(count - 1, studio.document.selectedRow + 1))
                    Keys.onDeletePressed: if (!studio.playing && studio.document.hasSelection) studio.document.deleteSelected()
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
                    visible: !studio.playing && navigationTabs.currentIndex === 0
                    enabled: visible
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
                    visible: !studio.playing && navigationTabs.currentIndex === 1
                    enabled: visible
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
                    PlainLabel {
                        id: assetFolderPath
                        Layout.fillWidth: true
                        text: studio.assets.rootPath
                        visible: text.length > 0
                        elide: Text.ElideMiddle
                        color: studio.mutedText
                        HoverHandler { id: folderHover }
                        PlainToolTip {
                            visible: folderHover.hovered && assetFolderPath.truncated
                            text: assetFolderPath.text
                        }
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
                            required property url assetThumbnail
                            required property string assetThumbnailError
                            property double thumbnailSubscription: 0
                            readonly property bool isModel: assetPath.toLowerCase().endsWith(".gltf")
                            readonly property bool wantsThumbnail: isModel && assetList.visible &&
                                y + height > assetList.contentY && y < assetList.contentY + assetList.height
                            function updateSubscription() {
                                if (wantsThumbnail && thumbnailSubscription === 0)
                                    thumbnailSubscription = studio.assets.requestThumbnail(index, assetId)
                                else if (!wantsThumbnail && thumbnailSubscription !== 0) {
                                    studio.assets.releaseThumbnail(thumbnailSubscription)
                                    thumbnailSubscription = 0
                                }
                            }
                            Component.onCompleted: updateSubscription()
                            Component.onDestruction: {
                                if (thumbnailSubscription !== 0)
                                    studio.assets.releaseThumbnail(thumbnailSubscription)
                            }
                            onWantsThumbnailChanged: updateSubscription()
                            width: assetList.width
                            implicitHeight: isModel ? StudioTheme.thumbnailSize + 2 * StudioTheme.compactGap
                                                    : StudioTheme.rowHeight
                            text: assetPath
                            highlighted: ListView.isCurrentItem
                            onClicked: assetList.currentIndex = index
                            contentItem: RowLayout {
                                spacing: StudioTheme.gap
                                Image {
                                    objectName: "assetThumbnailImage"
                                    readonly property bool thumbnailReady: status === Image.Ready
                                    visible: assetRow.isModel && !assetRow.assetThumbnailError.length
                                    Layout.preferredWidth: StudioTheme.thumbnailSize
                                    Layout.preferredHeight: StudioTheme.thumbnailSize
                                    fillMode: Image.PreserveAspectFit
                                    cache: false
                                    source: assetRow.assetThumbnail
                                }
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: StudioTheme.compactGap
                                    PlainLabel {
                                        Layout.fillWidth: true
                                        text: assetRow.text
                                        elide: Text.ElideMiddle
                                    }
                                    PlainLabel {
                                        visible: assetRow.assetThumbnailError.length > 0
                                        text: qsTr("Preview unavailable")
                                        font.pixelSize: StudioTheme.captionPixelSize
                                        color: StudioTheme.textSecondary
                                    }
                                }
                            }
                            background: Rectangle {
                                radius: 4
                                color: assetRow.highlighted ? StudioTheme.rowSelected : assetRow.hovered ? StudioTheme.rowHovered : "transparent"
                                border.color: studio.palette.highlight
                                border.width: assetRow.visualFocus ? 1 : 0
                            }
                            PlainToolTip {
                                visible: assetRow.hovered
                                text: assetRow.assetThumbnailError.length
                                    ? assetRow.assetPath + "\n" + assetRow.assetThumbnailError : assetRow.assetPath
                            }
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
                    PlainLabel {
                        id: assetStatusLabel
                        Layout.fillWidth: true
                        text: studio.assets.status || qsTr("Choose the folder that contains your assets.")
                        wrapMode: Text.Wrap
                        maximumLineCount: 4
                        elide: Text.ElideRight
                        color: studio.mutedText
                        HoverHandler { id: assetStatusHover }
                        PlainToolTip {
                            visible: assetStatusHover.hovered && assetStatusLabel.truncated
                            text: assetStatusLabel.text
                        }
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
                } else if (!studio.playing && event.modifiers === Qt.NoModifier) {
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
                visible: !studio.playing
                enabled: visible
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
                id: runtimeInspector
                objectName: "runtimeInspector"
                anchors.fill: parent
                anchors.margins: StudioTheme.panelPadding
                visible: studio.playing
                enabled: visible
                contentWidth: availableWidth
                clip: true
                ColumnLayout {
                    width: runtimeInspector.availableWidth
                    spacing: StudioTheme.gap
                    PanelTitle {
                        objectName: "simulationStateLabel"
                        text: studio.document.paused ? qsTr("Paused") : qsTr("Simulating")
                        color: StudioTheme.accent
                    }
                    PlainLabel {
                        objectName: "simulationTickLabel"
                        text: qsTr("Tick %1").arg(studio.document.simulationTick)
                    }
                    PlainLabel {
                        objectName: "contactCountLabel"
                        text: qsTr("Contact events %1").arg(studio.document.contactCount)
                    }
                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 1
                        color: StudioTheme.divider
                    }
                    PlainLabel {
                        Layout.fillWidth: true
                        wrapMode: Text.Wrap
                        font.weight: StudioTheme.sectionWeight
                        text: studio.document.hasSelection ? studio.document.selectedDisplayName : qsTr("Select an entity")
                    }
                    PlainLabel {
                        objectName: "runtimeSelectionLabel"
                        Layout.fillWidth: true
                        visible: studio.document.hasSelection
                        wrapMode: Text.Wrap
                        text: studio.document.runtimeSelection
                    }
                    PanelTitle {
                        objectName: "segmentStatus"
                        visible: studio.document.runtimeSegmentHealth >= 0
                        text: studio.document.runtimeSegmentHealth === 0 ? qsTr("Destroyed")
                            : qsTr("Health %1").arg(studio.document.runtimeSegmentHealth)
                    }
                    ColumnLayout {
                        visible: studio.document.runtimeSegmentHealth > 0
                        spacing: StudioTheme.gap
                        EditorButton {
                            objectName: "damageSegmentControl"
                            text: qsTr("Damage (25)")
                            onClicked: studio.document.damageSelectedSegment(studio.document.selectedId, 25)
                        }
                        EditorButton {
                            objectName: "breakSegmentControl"
                            text: qsTr("Break segment")
                            onClicked: studio.document.damageSelectedSegment(studio.document.selectedId,
                                studio.document.runtimeSegmentHealth)
                        }
                        PlainLabel {
                            visible: studio.document.paused
                            Layout.fillWidth: true
                            wrapMode: Text.Wrap
                            text: qsTr("Damage advances one tick while paused.")
                        }
                    }
                }
            }
            Controls.ScrollView {
                id: inspector
                objectName: "inspectorScroll"
                visible: !studio.playing
                enabled: visible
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
                    InspectorField {
                        id: entityNameField
                        objectName: "entityNameField"
                        property string editedEntity: ""
                        visible: studio.document.hasSelection
                        Layout.fillWidth: true
                        text: studio.document.selectedName
                        placeholderText: studio.document.selectedDisplayName
                        Accessible.name: qsTr("Object name")
                        inputMethodHints: Qt.ImhNoAutoUppercase
                        maximumLength: 256
                        onTextEdited: editedEntity = studio.document.selectedId
                        function commitName(): bool {
                            if (!editedEntity.length)
                                return true
                            const entity = editedEntity
                            editedEntity = ""
                            const accepted = entity !== studio.document.selectedId
                                          || studio.document.renameSelected(entity, text)
                            text = Qt.binding(() => studio.document.selectedName)
                            return accepted
                        }
                        onEditingFinished: commitName()
                        Keys.onEscapePressed: {
                            editedEntity = ""
                            text = Qt.binding(() => studio.document.selectedName)
                            focus = false
                        }
                        Controls.ToolTip.visible: hovered && !activeFocus
                        Controls.ToolTip.text: qsTr("Object name · %1").arg(studio.document.selectedId)
                    }
                    Controls.Label {
                        visible: studio.document.selectedMeshAsset.length > 0
                        Layout.fillWidth: true
                        text: qsTr("Mesh assigned")
                        elide: Text.ElideMiddle
                        Controls.ToolTip.visible: meshHover.hovered
                        Controls.ToolTip.text: studio.document.selectedMeshAsset
                        HoverHandler { id: meshHover }
                    }
                    ColumnLayout {
                        visible: studio.document.selectedMeshAsset.length > 0
                        Layout.fillWidth: true
                        spacing: StudioTheme.compactGap
                        Controls.Label { text: qsTr("Visual material") }
                        RowLayout {
                            Layout.fillWidth: true
                            Controls.ComboBox {
                                id: finishChoice
                                objectName: "surfaceFinishControl"
                                Accessible.name: qsTr("Visual material")
                                Layout.fillWidth: true
                                model: [qsTr("From model"), qsTr("Chalk"), qsTr("Clay"), qsTr("Graphite")]
                                currentIndex: studio.document.selectedSurfaceFinish
                                onActivated: index => studio.document.setSelectedSurfaceFinish(studio.document.selectedId, index)
                            }
                            Rectangle {
                                visible: finishChoice.currentIndex > 0
                                Layout.preferredWidth: StudioTheme.iconSize
                                Layout.preferredHeight: StudioTheme.iconSize
                                radius: StudioTheme.controlRadius
                                color: visible ? studio.finishColors[finishChoice.currentIndex - 1] : StudioTheme.panelBackground
                                border.color: StudioTheme.controlBorder
                            }
                        }
                    }
                    EditorButton {
                        visible: studio.document.selectedMeshAsset.length > 0
                        text: qsTr("Remove mesh")
                        onClicked: studio.document.setSelectedMeshAsset("")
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
                        Controls.Label { text: "X"; color: StudioTheme.axisX }
                        CoordinateField { id: axisX; objectName: studio.transformFieldPrefix + "X"; Layout.fillWidth: true; Accessible.name: qsTr("%1, X").arg(studio.transformFieldLabel) }
                        Controls.Label { text: "Y"; color: StudioTheme.axisY }
                        CoordinateField { id: axisY; objectName: studio.transformFieldPrefix + "Y"; Layout.fillWidth: true; Accessible.name: qsTr("%1, Y").arg(studio.transformFieldLabel) }
                        Controls.Label { text: "Z"; color: StudioTheme.axisZ }
                        CoordinateField { id: axisZ; objectName: studio.transformFieldPrefix + "Z"; Layout.fillWidth: true; Accessible.name: qsTr("%1, Z").arg(studio.transformFieldLabel) }
                    }
                    EditorButton {
                        id: applyTransformControl
                        objectName: viewport.transformTool === VulkanViewport.Rotate ? "applyRotationControl"
                                  : viewport.transformTool === VulkanViewport.Scale ? "applyScaleControl" : "applyPositionControl"
                        visible: studio.document.hasSelectedTransform
                        enabled: visible && axisX.readyToApply && axisY.readyToApply && axisZ.readyToApply
                                 && (axisX.edited || axisY.edited || axisZ.edited)
                        text: viewport.transformTool === VulkanViewport.Rotate ? qsTr("Apply rotation")
                            : viewport.transformTool === VulkanViewport.Scale ? qsTr("Apply scale") : qsTr("Apply position")
                        onClicked: studio.applyTransform()
                    }
                    Rectangle { visible: studio.document.hasSelectedTransform; Layout.fillWidth: true; Layout.preferredHeight: 1; color: studio.edgeColor }
                    PlainLabel {
                        visible: studio.document.hasSelectedTransform
                        Layout.fillWidth: true
                        elide: Text.ElideRight
                        text: studio.document.selectedParentName.length ? qsTr("Parent · %1").arg(studio.document.selectedParentName)
                                                                     : qsTr("Parent · Scene root")
                    }
                    Controls.ComboBox {
                        id: parentChoice
                        objectName: "parentEntityControl"
                        palette.dark: StudioTheme.textSecondary
                        visible: studio.document.hasSelectedTransform
                        enabled: count > 1 && studio.document.selectedBodyMotion === StudioDocument.StaticBody
                        Layout.fillWidth: true
                        model: studio.document
                        textRole: "displayName"
                        valueRole: "entityId"
                        currentIndex: -1
                        displayText: currentIndex < 0 ? qsTr("Choose parent…") : currentText
                        Accessible.name: qsTr("New parent entity")
                        delegate: Controls.ItemDelegate {
                            id: parentRow
                            required property int index
                            required property string displayName
                            width: parentChoice.width
                            text: displayName
                            highlighted: parentChoice.highlightedIndex === index
                            contentItem: PlainLabel {
                                text: parentRow.text
                                elide: Text.ElideRight
                                verticalAlignment: Text.AlignVCenter
                            }
                        }
                    }
                    RowLayout {
                        visible: studio.document.hasSelectedTransform
                        spacing: 5
                        EditorButton {
                            objectName: "applyParentControl"
                            text: qsTr("Reparent")
                            enabled: parentChoice.enabled && parentChoice.currentIndex >= 0 && parentChoice.currentValue !== studio.document.selectedId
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
                        Controls.Label { text: "X"; color: StudioTheme.axisX }
                        CoordinateField { id: boxX; boxField: true; Layout.fillWidth: true; Accessible.name: qsTr("Box half-extent, X") }
                        Controls.Label { text: "Y"; color: StudioTheme.axisY }
                        CoordinateField { id: boxY; boxField: true; Layout.fillWidth: true; Accessible.name: qsTr("Box half-extent, Y") }
                        Controls.Label { text: "Z"; color: StudioTheme.axisZ }
                        CoordinateField { id: boxZ; boxField: true; Layout.fillWidth: true; Accessible.name: qsTr("Box half-extent, Z") }
                    }
                    RowLayout {
                        visible: studio.document.hasSelectedBoxCollider
                        EditorButton {
                            id: applyBoxControl
                            text: qsTr("Apply")
                            enabled: parent.visible && boxX.readyToApply && boxY.readyToApply && boxZ.readyToApply
                                     && (boxX.edited || boxY.edited || boxZ.edited)
                            onClicked: studio.applyBox()
                        }
                        EditorButton {
                            objectName: "removeBoxColliderControl"
                            text: qsTr("Remove box")
                            enabled: !studio.document.hasSelectedRigidBody && !studio.document.hasSelectedDestructibleSegment
                            onClicked: studio.document.removeSelectedBoxCollider()
                        }
                    }
                    RigidBodyInspector {
                        id: bodyInspector
                        Layout.fillWidth: true
                        visible: studio.document.hasSelectedBoxCollider
                        document: studio.document
                    }
                    SegmentInspector {
                        id: segmentInspector
                        Layout.fillWidth: true
                        visible: studio.document.hasSelectedBoxCollider
                                 && studio.document.selectedBodyMotion === StudioDocument.StaticBody
                        document: studio.document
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
            PlainLabel {
                text: studio.sceneTitle + (studio.document.dirty ? qsTr(" · Unsaved") : "")
                color: studio.document.dirty ? studio.palette.highlight : studio.mutedText
                Layout.maximumWidth: studio.width * 0.3
                elide: Text.ElideRight
            }
            PlainLabel {
                id: errorLabel
                Layout.fillWidth: true
                text: studio.document.errorMessage || viewport.colliderError || studio.assets.sceneAssetError
                horizontalAlignment: Text.AlignRight
                elide: Text.ElideRight
                color: StudioTheme.textError
                HoverHandler { id: errorHover }
                PlainToolTip { visible: errorHover.hovered && errorLabel.text.length > 0; text: errorLabel.text }
            }
        }
    }

    Shortcut { sequences: [StandardKey.New]; enabled: studio.editShortcutsEnabled; onActivated: studio.requestAction("new") }
    Shortcut { sequences: [StandardKey.Open]; enabled: studio.editShortcutsEnabled; onActivated: studio.requestAction("open") }
    Shortcut { sequences: [StandardKey.Save]; enabled: studio.editShortcutsEnabled; onActivated: studio.requestSave("", false) }
    Shortcut { sequences: [StandardKey.SaveAs]; enabled: studio.editShortcutsEnabled; onActivated: studio.requestSave("", true) }
    Shortcut {
        sequences: [StandardKey.Undo]
        enabled: studio.document.canUndo && !studio.editingField && studio.editShortcutsEnabled
        onActivated: studio.document.undo()
    }
    Shortcut {
        sequences: [StandardKey.Redo]
        enabled: studio.document.canRedo && !studio.editingField && studio.editShortcutsEnabled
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
