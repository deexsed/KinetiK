import QtQuick
import KinetiK.Studio

InspectorField {
    id: field
    property bool edited: false
    property bool available: true
    property bool positive: false
    property bool angleField: false
    property real minimum: -maximumFloat
    property real maximum: maximumFloat
    readonly property var numberLocale: Qt.locale()
    readonly property real maximumFloat: 3.4028234663852886e38
    readonly property real parsedValue: parseValue(text, acceptableInput)
    readonly property bool readyToApply: !edited || Number.isFinite(parsedValue)

    function setValue(value: real) {
        text = available ? value.toLocaleString(numberLocale, "g", 7) : ""
        edited = false
    }

    function parseValue(input: string, acceptable: bool): real {
        if (!acceptable)
            return NaN
        try {
            const value = Number.fromLocaleString(numberLocale, input)
            if (!Number.isFinite(value))
                return NaN
            if (angleField)
                return value
            if (Math.abs(value) > maximumFloat)
                return NaN
            const rounded = Math.fround(value)
            if (rounded < minimum || rounded > maximum || (positive ? rounded <= 0 : value !== 0 && rounded === 0))
                return NaN
            return value
        } catch (_) {
            return NaN
        }
    }

    function editedValue(original: real): real {
        return edited ? parsedValue : original
    }

    inputMethodHints: Qt.ImhFormattedNumbersOnly
    color: readyToApply ? StudioTheme.textPrimary : StudioTheme.textError
    validator: DoubleValidator {
        locale: field.numberLocale.name
        bottom: field.positive || field.minimum >= 0 ? 0 : field.angleField ? -Infinity : field.minimum
        top: field.angleField ? Infinity : field.maximum
    }
    onTextEdited: edited = true
}
