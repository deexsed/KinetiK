import QtQuick.Controls.Basic as Controls
import KinetiK.Studio

Controls.ApplicationWindow {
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
    palette.placeholderText: StudioTheme.textSecondary
}
