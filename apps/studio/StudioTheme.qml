pragma Singleton
import QtQuick

QtObject {
    readonly property string fontFamily: "Segoe UI"
    readonly property int bodyPixelSize: 13
    readonly property int sectionPixelSize: 14
    readonly property int captionPixelSize: 12
    readonly property int sectionWeight: Font.DemiBold

    readonly property int controlHeight: 29
    readonly property int lightingValueWidth: 84
    readonly property int sliderTrackHeight: 4
    readonly property int sliderHandleSize: 15
    readonly property int controlRadius: 4
    readonly property int rowHeight: 28
    readonly property int iconSize: 15
    readonly property int thumbnailSize: 48
    readonly property int materialMenuWidth: 298
    readonly property int materialPreviewSize: 62
    readonly property int compactGap: 4
    readonly property int gap: 6
    readonly property int panelPadding: 8

    readonly property color windowBackground: "#101C2B"
    readonly property color panelBackground: "#162940"
    readonly property color inputBackground: "#0F1F30"
    readonly property color alternateBackground: "#172C41"
    readonly property color divider: "#294258"
    readonly property color controlBorder: "#627F92"

    readonly property color textPrimary: "#EBF1F8"
    readonly property color textSecondary: "#A8BED1"
    readonly property color textDisabled: "#91A8BB"
    readonly property color textOnAccent: windowBackground
    readonly property color textError: "#FFB2AD"
    readonly property color accent: "#55E3D5"

    readonly property color buttonBackground: "#1E3650"
    readonly property color buttonHovered: "#28445E"
    readonly property color buttonPressed: "#36516A"
    readonly property color buttonSelected: "#254B47"
    readonly property color rowHovered: "#233F58"
    readonly property color rowSelected: "#25504D"
    readonly property color paletteDark: "#20463F"
    readonly property color paletteMid: "#487083"

    readonly property color axisX: "#F79391"
    readonly property color axisY: "#86D9AB"
    readonly property color axisZ: "#91BDF2"
}
