pragma ComponentBehavior: Bound

import QtQuick
import qs.Common
import qs.DCommon.Widgets
import qs.Modules.DDash
import "../../../Services/LyricsModel.js" as LyricsModel
import "../../../Common/Format.js" as Format

Item {
    id: root
    readonly property var _pal: Theme.ofWindow(Window.window)

    LayoutMirroring.enabled: false
    LayoutMirroring.childrenInherit: true

    required property var controller
    required property var part
    required property color accent
    property bool synced: true
    property bool following: true
    property int distance: 0
    property bool animationsEnabled: true
    property bool smoothHighlight: true
    property bool inViewport: false
    property bool desktopStyle: false
    property real leadFontSize: Theme.fontSizeXLarge

    readonly property string secondaryRole: part.secondaryRole ?? ""
    readonly property bool secondary: secondaryRole !== ""
    readonly property bool showSecondary: !secondary || (secondaryRole === "translation" ? controller.showTranslation : controller.showPronunciation)
    readonly property bool secondaryCurrent: secondary && synced && controller.sampleTime >= part.t && controller.sampleTime < part.e
    readonly property bool current: !secondary && synced && controller.sampleTime >= part.t && controller.sampleTime < part.e
    readonly property bool highlighted: !secondary && synced && controller.sampleTime >= part.t && (current || distance === 0)
    readonly property bool timedWords: LyricsModel.usesWordTiming(part, synced, secondary)
    readonly property bool emphasize: !secondary && synced && following
    readonly property bool lead: !secondary && (current || (distance === 0 && !part.background))
    readonly property int reach: lead ? 0 : Math.max(1, distance)
    readonly property real textScale: desktopStyle || secondary ? 1 : reach === 0 || !emphasize ? 1 : reach === 1 ? (Theme.fontSizeMedium + Theme.fontSizeLarge) / (Theme.fontSizeXLarge * 2) : Theme.fontSizeSmall / Theme.fontSizeXLarge
    readonly property int wordRevision: highlighted || (desktopStyle && secondary) ? controller.wordRevision : -1
    readonly property bool sweep: smoothHighlight && animationsEnabled
    readonly property bool animateWords: current && timedWords && sweep && controller.enabled && controller.playing && visible && inViewport
    readonly property int alignment: part.side === 0 ? Text.AlignHCenter : (part.side < 0) !== I18n.isRtl ? Text.AlignLeft : Text.AlignRight
    readonly property color secondaryColor: desktopStyle ? (secondaryCurrent ? _pal.onSurface : _pal.onSurfaceVariant) : Qt.tint(_pal.onSurfaceVariant, _pal.withAlpha(accent, DashMetrics.lyricsSecondaryAccentMix))
    readonly property real desktopFitFontSize: {
        if (!desktopStyle || width <= 0 || widthMeasure.width <= 0)
            return leadFontSize;
        return Math.max(11, Math.min(leadFontSize, (width - Theme.spacingS) * 100 / widthMeasure.width));
    }
    property real wordStart: -1
    property real wordProgress: 1

    visible: showSecondary
    implicitHeight: visible ? Math.ceil(line.implicitHeight * textScale) + (secondary ? DashMetrics.lyricsSecondarySpacing : Theme.spacingS) : 0
    opacity: secondary ? (desktopStyle ? DashMetrics.desktopLyricsSecondaryOpacity : DashMetrics.lyricsSecondaryOpacity) : reach === 0 || !emphasize ? 1 : reach === 1 ? DashMetrics.lyricsNearOpacity : DashMetrics.lyricsFarOpacity
    onWordRevisionChanged: updateWordProgress()
    onAnimateWordsChanged: updateWordProgress()
    onSweepChanged: updateWordProgress()

    function highlightedText(activeOnly) {
        return part.w.map(word => {
            const state = LyricsModel.karaokeWordState(word.t, wordStart, highlighted);
            const active = highlighted && word.t === wordStart;
            const text = Format.escapeHtml(word.x).replace(/\n/g, "<br>");
            if (activeOnly)
                return active ? text : '<font color="transparent">' + text + '</font>';
            if (desktopStyle)
                return '<font color="' + _pal.onSurface + '">' + text + '</font>';
            const sung = highlighted && word.t < wordStart;
            const color = sung || (active && !sweep) ? accent : active ? "transparent" : _pal.onSurfaceVariant;
            return '<font color="' + color + '">' + text + '</font>';
        }).join("");
    }

    function desktopKaraokeText() {
        return part.w.map(word => {
            const color = highlighted && word.t <= wordStart ? accent : "transparent";
            return '<font color="' + color + '">' + Format.escapeHtml(word.x).replace(/\n/g, "<br>") + '</font>';
        }).join("");
    }

    function desktopKaraokeClipWidth() {
        if (!desktopStyle || !timedWords || !highlighted || wordStart < 0 || width <= 0)
            return 0;
        const fullWidth = desktopTextMetrics.width;
        const prefixWidth = desktopPrefixMetrics.width;
        const textStart = alignment === Text.AlignHCenter ? Math.max(0, (line.width - fullWidth) / 2) : alignment === Text.AlignRight ? Math.max(0, line.width - fullWidth) : 0;
        return Math.max(0, Math.min(line.width, textStart + prefixWidth + currentWordMetrics.width * wordProgress));
    }

    readonly property real desktopKaraokeClipX: I18n.isRtl ? line.width - desktopKaraokeClipWidth() : 0
    readonly property real desktopKaraokeClipW: desktopKaraokeClipWidth()

    readonly property string desktopPrefixText: {
        if (!timedWords || wordStart < 0)
            return "";
        let text = "";
        for (const word of part.w) {
            if (word.t >= wordStart)
                break;
            text += word.x;
        }
        return text;
    }

    readonly property string desktopCurrentWordText: {
        if (!timedWords || wordStart < 0)
            return "";
        let text = "";
        for (const word of part.w) {
            if (word.t === wordStart)
                text += word.x;
        }
        return text;
    }

    TextMetrics {
        id: widthMeasure
        text: root.desktopStyle ? root.part?.x ?? "" : ""
        font.family: Theme.fontFamily
        font.pixelSize: 100
        font.weight: root.desktopStyle ? Theme.fontWeightBold : Theme.fontWeightMedium
    }

    TextMetrics {
        id: desktopTextMetrics
        text: root.desktopStyle ? root.part?.x ?? "" : ""
        font: line.font
    }

    TextMetrics {
        id: desktopPrefixMetrics
        text: root.desktopPrefixText
        font: line.font
    }

    TextMetrics {
        id: currentWordMetrics
        text: root.desktopCurrentWordText
        font: line.font
    }

    function updateWordProgress() {
        wordMotion.stop();
        if (!highlighted || !timedWords) {
            wordStart = -1;
            wordProgress = 1;
            return;
        }
        const at = controller.currentTime();
        const timing = controller.wordTiming(part, at);
        wordStart = timing.t;
        wordProgress = sweep && timing.e > timing.t ? Math.max(0, Math.min(1, (at - timing.t) / (timing.e - timing.t))) : 1;
        if (!animateWords || controller.rate <= 0 || timing.e <= at || wordProgress >= 1)
            return;
        wordMotion.from = wordProgress;
        wordMotion.duration = Math.ceil(Math.min(2147483647, (timing.e - at) * 1000 / controller.rate));
        wordMotion.start();
    }

    Behavior on opacity {
        enabled: root.animationsEnabled
        NumberAnimation {
            duration: Theme.expressiveDurations.expressiveEffects
            easing.type: Easing.BezierSpline
            easing.bezierCurve: Theme.expressiveCurves.expressiveEffects
        }
    }

    NumberAnimation {
        id: wordMotion
        target: root
        property: "wordProgress"
        to: 1
    }

    Item {
        y: (root.implicitHeight - height) / 2
        width: parent.width
        height: Math.ceil(line.implicitHeight * root.textScale)

        StyledText {
            id: line
            anchors.centerIn: parent
            width: parent.width
            text: root.timedWords ? root.highlightedText(false) : root.part.x || "\u00a0"
            textFormat: root.timedWords ? Text.StyledText : Text.PlainText
            Accessible.name: root.part.x
            Accessible.description: root.secondary ? (root.secondaryRole === "translation" ? I18n.tr("Translation") : I18n.tr("Pronunciation")) : root.part.voiceName || ""
            color: root.secondary ? root.secondaryColor : root.desktopStyle && !root.timedWords ? (root.current ? root.accent : _pal.onSurfaceVariant) : root.highlighted ? root.accent : (root.desktopStyle ? _pal.onSurface : _pal.onSurfaceVariant)
            opacity: root.desktopStyle && root.secondary ? (root.secondaryCurrent ? 1 : DashMetrics.desktopLyricsSecondaryBaseOpacity) : root.desktopStyle && !root.timedWords && !root.current ? DashMetrics.desktopLyricsFallbackBaseOpacity : 1
            style: root.desktopStyle ? Text.Outline : Text.Normal
            styleColor: root.desktopStyle ? _pal.withAlpha(_pal.surface, DashMetrics.desktopLyricsOutlineOpacity) : "transparent"
            Behavior on color {
                enabled: root.sweep && (!root.desktopStyle || root.timedWords && !root.secondary)
                ColorAnimation {
                    duration: Theme.expressiveDurations.expressiveEffects
                    easing.type: Easing.BezierSpline
                    easing.bezierCurve: Theme.expressiveCurves.expressiveEffects
                }
            }
            font.pixelSize: root.secondary ? Math.max(root.desktopStyle ? Theme.fontSizeSmall * (root.secondaryRole === "pronunciation" ? DashMetrics.desktopLyricsPronunciationScale : DashMetrics.desktopLyricsTranslationScale) : Theme.fontSizeSmall, Math.round(root.desktopStyle ? root.desktopFitFontSize * (root.secondaryRole === "pronunciation" ? DashMetrics.desktopLyricsPronunciationScale : DashMetrics.desktopLyricsTranslationScale) : root.leadFontSize * DashMetrics.lyricsSecondaryFontScale)) : root.desktopStyle ? root.desktopFitFontSize : root.part.background || !root.emphasize ? Math.round(root.leadFontSize * Theme.fontSizeLarge / Theme.fontSizeXLarge) : root.leadFontSize
            font.weight: root.desktopStyle && !root.secondary ? Theme.fontWeightBold : root.synced && !root.part.background && !root.secondary ? Theme.fontWeightBold : Theme.fontWeightMedium
            scale: root.textScale
            Behavior on scale {
                enabled: root.animationsEnabled
                NumberAnimation {
                    duration: Theme.expressiveDurations.expressiveDefaultSpatial
                    easing.type: Easing.BezierSpline
                    easing.bezierCurve: Theme.expressiveCurves.expressiveDefaultSpatial
                }
            }
            transformOrigin: root.alignment === Text.AlignHCenter ? Item.Center : root.alignment === Text.AlignLeft ? Item.Left : Item.Right
            lineHeight: DashMetrics.lyricsLineHeight
            horizontalAlignment: root.alignment
            wrapMode: root.desktopStyle ? Text.NoWrap : Text.WrapAtWordBoundaryOrAnywhere
            elide: Text.ElideNone

            StyledText {
                anchors.fill: parent
                visible: !root.desktopStyle && root.highlighted && root.timedWords && root.sweep
                text: root.timedWords ? root.highlightedText(true) : ""
                textFormat: Text.StyledText
                Accessible.ignored: true
                font: line.font
                color: Qt.tint(_pal.onSurfaceVariant, _pal.withAlpha(root.accent, root.wordProgress))
                lineHeight: line.lineHeight
                horizontalAlignment: line.horizontalAlignment
                wrapMode: line.wrapMode
                elide: Text.ElideNone
            }

            Item {
                x: root.desktopKaraokeClipX
                y: 0
                width: root.desktopKaraokeClipW
                height: parent.height
                visible: root.desktopStyle && root.highlighted && root.timedWords && root.wordStart >= 0 && width > 0
                clip: true

                StyledText {
                    x: -parent.x
                    width: line.width
                    height: line.height
                    text: root.desktopKaraokeText()
                    textFormat: Text.StyledText
                    Accessible.ignored: true
                    font: line.font
                    style: Text.Normal
                    color: root.accent
                    lineHeight: line.lineHeight
                    horizontalAlignment: line.horizontalAlignment
                    wrapMode: line.wrapMode
                    elide: Text.ElideNone
                }
            }
        }

    }
}
