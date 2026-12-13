pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic as Controls
import QtQuick.Layouts
import KinetiK
import KinetiK.Studio

ColumnLayout {
    id: inspector
    required property StudioDocument document
    required property AssetBrowser assets
    required property var finishes
    readonly property string entity: document.selectedId
    readonly property string mesh: document.selectedMeshAsset
    spacing: StudioTheme.compactGap

    onEntityChanged: choice.popup.close()
    onMeshChanged: choice.popup.close()

    RowLayout {
        Layout.fillWidth: true
        Controls.Label {
            Layout.fillWidth: true
            text: qsTr("Visual material")
            elide: Text.ElideRight
        }
        Rectangle {
            visible: choice.currentIndex > 0
            Layout.preferredWidth: StudioTheme.iconSize
            Layout.preferredHeight: StudioTheme.iconSize
            radius: StudioTheme.controlRadius
            color: choice.currentIndex > 0 ? inspector.finishes[choice.currentIndex - 1].color
                                            : StudioTheme.panelBackground
            border.color: StudioTheme.controlBorder
        }
    }
    Controls.ComboBox {
        id: choice
        objectName: "surfaceFinishControl"
        Accessible.name: qsTr("Visual material")
        Layout.fillWidth: true
        model: [qsTr("From model"), qsTr("Chalk"), qsTr("Clay"), qsTr("Graphite")]
        currentIndex: inspector.document.selectedSurfaceFinish
        onActivated: index => inspector.document.setSelectedSurfaceFinish(inspector.entity, index)
        popup.width: Math.max(width, StudioTheme.materialMenuWidth)
        popup.x: choice.width - choice.popup.width

        delegate: Controls.ItemDelegate {
            id: row
            required property int index
            required property string modelData
            readonly property var finish: index > 0 ? inspector.finishes[index - 1] : null
            readonly property string details: finish
                ? qsTr("Roughness %1   Metallic %2").arg(finish.roughness.toFixed(2)).arg(finish.metallic.toFixed(2))
                : qsTr("Original materials and textures")
            readonly property bool requesting: choice.popup.visible && inspector.mesh.length > 0
            property double subscription: 0
            property var preview: ({})
            width: choice.popup.availableWidth
            padding: StudioTheme.gap
            text: modelData
            Accessible.description: preview.error ? details + ". " + preview.error : details
            highlighted: choice.highlightedIndex === index

            function subscribe() {
                if (subscription)
                    inspector.assets.releaseThumbnail(subscription)
                subscription = requesting ? inspector.assets.requestMaterialThumbnail(inspector.mesh, index) : 0
                preview = requesting ? inspector.assets.thumbnailPreview(subscription) : ({})
            }

            onRequestingChanged: subscribe()
            Component.onDestruction: {
                if (subscription && inspector.assets)
                    inspector.assets.releaseThumbnail(subscription)
            }
            Connections {
                target: inspector.assets
                enabled: row.requesting
                function onModelReset() { row.subscribe() }
                function onDataChanged() { row.preview = inspector.assets.thumbnailPreview(row.subscription) }
            }
            background: Rectangle {
                color: row.highlighted ? StudioTheme.rowSelected : row.hovered ? StudioTheme.rowHovered
                                                                              : StudioTheme.panelBackground
                border.color: row.highlighted ? StudioTheme.accent : StudioTheme.panelBackground
            }
            contentItem: RowLayout {
                spacing: StudioTheme.panelPadding
                Image {
                    objectName: "materialThumbnail" + row.index
                    readonly property bool thumbnailReady: status === Image.Ready
                    Layout.preferredWidth: StudioTheme.materialPreviewSize
                    Layout.preferredHeight: StudioTheme.materialPreviewSize
                    fillMode: Image.PreserveAspectFit
                    cache: false
                    source: row.preview.url ?? ""
                    Controls.BusyIndicator {
                        anchors.centerIn: parent
                        running: row.requesting && !row.preview.url && !row.preview.error
                    }
                    Rectangle {
                        visible: !!row.preview.error && !!row.finish
                        anchors.fill: parent
                        anchors.margins: StudioTheme.gap
                        radius: StudioTheme.controlRadius
                        color: row.finish ? row.finish.color : StudioTheme.panelBackground
                        border.color: StudioTheme.controlBorder
                    }
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: StudioTheme.compactGap
                    RowLayout {
                        Layout.fillWidth: true
                        Controls.Label {
                            Layout.fillWidth: true
                            text: row.modelData
                            font.weight: StudioTheme.sectionWeight
                            color: choice.currentIndex === row.index ? StudioTheme.accent : StudioTheme.textPrimary
                            elide: Text.ElideRight
                        }
                        Controls.Label {
                            visible: !!row.finish
                            text: row.finish ? String(row.finish.color).toUpperCase() : ""
                            color: StudioTheme.textSecondary
                            font.pixelSize: StudioTheme.captionPixelSize
                        }
                    }
                    Controls.Label {
                        Layout.fillWidth: true
                        text: row.details
                        wrapMode: Text.WordWrap
                        font.pixelSize: StudioTheme.captionPixelSize
                        color: StudioTheme.textSecondary
                    }
                    Controls.Label {
                        visible: !!row.preview.error
                        Layout.fillWidth: true
                        text: row.preview.error ?? ""
                        textFormat: Text.PlainText
                        elide: Text.ElideRight
                        color: StudioTheme.textError
                        font.pixelSize: StudioTheme.captionPixelSize
                    }
                }
            }
        }
    }
}
