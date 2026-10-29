pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Effects
import qs.Common
import qs.Services
import qs.Modules.DDash
import qs.Modules.DDash.Media
import "./DesktopLyricsModel.js" as DesktopLyricsModel

Item {
    id: root

    property real widgetWidth: 480
    property real widgetHeight: 112
    property real defaultWidth: 480
    property real defaultHeight: 112
    property real minWidth: 380
    property real minHeight: neededHeight(minFontSize)
    property real maxHeight: maxHeightHint
    property real maxHeightHint: neededHeight(maxFontSize)
    property string instanceId: ""
    property var instanceData: null
    property var requestResize: null

    readonly property LyricsController controller: LyricsService.controller
    readonly property int activeIndex: controller.activeIndex
    readonly property int minFontSize: DashMetrics.desktopLyricsMinFontSize
    readonly property int maxFontSize: DashMetrics.desktopLyricsMaxFontSize
    readonly property real fontSize: Math.max(minFontSize, Math.min(maxFontSize, width / DashMetrics.desktopLyricsFontWidthFactor))
    readonly property real fontLineRatio: fontProbe.height / 100
    readonly property real mainZoneHeight: mainHeight(fontSize)
    readonly property var activeLine: activeIndex >= 0 && activeIndex < controller.lines.length ? controller.lines[activeIndex] : null
    readonly property var currentTranslationParts: activeLine ? activeLine.parts.filter(part => part.secondaryRole === "translation" && controller.showTranslation && !!part.x) : []
    readonly property var currentPronunciationParts: activeLine ? activeLine.parts.filter(part => part.secondaryRole === "pronunciation" && controller.showPronunciation && !!part.x) : []
    readonly property real secondarySlotHeight: secondaryHeightFor(fontSize)
    readonly property real slotHeight: mainZoneHeight + secondarySlotHeight
    readonly property real contentPadTop: Theme.spacingS
    readonly property real contentPadBottom: Theme.spacingS
    readonly property real contentPadSide: Theme.spacingS
    readonly property real focusSlotY: contentPadTop + mainZoneHeight
    readonly property bool hasLyrics: !controller.stopped && controller.state === "ready" && controller.synced && controller.lines.length > 0 && activeIndex >= 0
    readonly property bool animationsEnabled: !SettingsData.reduceMotion && Theme.currentAnimationSpeed !== SettingsData.AnimationSpeed.None
    property int lastSeenIndex: -1
    property int windowStartIndex: 0
    property bool rebasingWindow: false
    property int windowRebaseRevision: 0

    Text {
        id: fontProbe
        visible: false
        text: "Ag茅"
        font.family: Theme.fontFamily
        font.pixelSize: 100
    }

    LyricsSubscription {
        active: true
    }

    function mainHeight(size) {
        return Math.ceil(size * fontLineRatio) + Theme.spacingXS;
    }

    function secondaryHeight(size, role) {
        const ratio = role === "pronunciation" ? DashMetrics.desktopLyricsPronunciationScale : DashMetrics.desktopLyricsTranslationScale;
        return Math.ceil(size * ratio * fontLineRatio) + Theme.spacingXXS;
    }

    function secondaryHeightFor(size) {
        const translationHeight = currentTranslationParts.length * secondaryHeight(size, "translation");
        const pronunciationHeight = currentPronunciationParts.length * secondaryHeight(size, "pronunciation");
        const rows = currentTranslationParts.length + currentPronunciationParts.length;
        return translationHeight + pronunciationHeight + Math.max(0, rows - 1) * Theme.spacingXXS;
    }

    function neededHeight(size) {
        const main = mainHeight(size);
        return contentPadTop + contentPadBottom + main * 3 + secondaryHeightFor(size);
    }

    function lineYFor(index) {
        return index * mainZoneHeight + (index > activeIndex ? secondarySlotHeight : 0);
    }

    function scrollTo(index, animate) {
        if (index < 0)
            return;
        const target = focusSlotY - index * mainZoneHeight;
        scrollMotion.stop();
        if (!animate || !animationsEnabled || index < windowStartIndex || index >= windowStartIndex + 3) {
            rebaseWindow(index);
            lyricColumn.y = target;
            return;
        }
        scrollMotion.from = lyricColumn.y;
        scrollMotion.to = target;
        scrollMotion.start();
    }

    function rebaseWindow(index) {
        const nextStart = DesktopLyricsModel.windowStartFor(index);
        if (nextStart === windowStartIndex)
            return;
        rebasingWindow = true;
        windowStartIndex = nextStart;
        const revision = ++windowRebaseRevision;
        Qt.callLater(() => {
            if (DesktopLyricsModel.isCurrentRebase(revision, root.windowRebaseRevision))
                root.rebasingWindow = false;
        });
    }

    function fitHeight() {
        if (typeof requestResize !== "function" || width <= 0)
            return;
        const wanted = Math.min(maxHeightHint, Math.round(neededHeight(fontSize)));
        if (Math.abs(height - wanted) > 2)
            requestResize(Math.round(width), wanted);
    }

    onActiveIndexChanged: {
        const jumped = lastSeenIndex < 0 || activeIndex < 0 || Math.abs(activeIndex - lastSeenIndex) > 1;
        lastSeenIndex = activeIndex;
        scrollTo(activeIndex, !jumped);
        heightSettle.restart();
    }
    onMainZoneHeightChanged: {
        scrollTo(activeIndex, false);
        heightSettle.restart();
    }
    onSecondarySlotHeightChanged: heightSettle.restart()
    onWidthChanged: heightSettle.restart()
    onCurrentTranslationPartsChanged: heightSettle.restart()
    onCurrentPronunciationPartsChanged: heightSettle.restart()

    Component.onCompleted: Qt.callLater(() => {
        scrollTo(activeIndex, false);
        heightSettle.restart();
    })

    Timer {
        id: heightSettle
        interval: 180
        repeat: false
        onTriggered: root.fitHeight()
    }

    NumberAnimation {
        id: scrollMotion
        target: lyricColumn
        property: "y"
        duration: DashMetrics.desktopLyricsTransitionDuration
        easing.type: Easing.InOutCubic
        onFinished: root.rebaseWindow(root.activeIndex)
    }

    opacity: hasLyrics ? 1 : 0
    clip: true

    Behavior on opacity {
        enabled: root.animationsEnabled
        NumberAnimation {
            duration: Theme.expressiveDurations.expressiveEffects
            easing.type: Easing.BezierSpline
            easing.bezierCurve: Theme.expressiveCurves.expressiveEffects
        }
    }

    Item {
        id: lyricColumn
        x: root.contentPadSide
        y: root.focusSlotY
        width: parent.width - root.contentPadSide * 2
        height: root.controller.lines.length * root.mainZoneHeight + root.secondarySlotHeight

        Repeater {
            model: 3

            delegate: Item {
                id: lyricLine
                required property int index
                readonly property int lyricIndex: root.windowStartIndex + index
                readonly property var lineData: lyricIndex >= 0 && lyricIndex < root.controller.lines.length ? root.controller.lines[lyricIndex] : null

                readonly property bool isCurrent: lyricIndex === root.activeIndex
                readonly property bool inWindow: lineData !== null
                readonly property var primaryParts: lineData ? lineData.parts.filter(part => !part.secondaryRole) : []
                readonly property var secondaryParts: inWindow && isCurrent ? lineData.parts.filter(part => (part.secondaryRole === "translation" && root.controller.showTranslation) || (part.secondaryRole === "pronunciation" && root.controller.showPronunciation)) : []
                readonly property real distance: Math.abs(index - 1)
                readonly property real globalY: lyricColumn.y + y
                readonly property real visualBottom: globalY + height
                readonly property real edgeFade: {
                    const zone = Math.max(DashMetrics.desktopLyricsEdgeFadeMin, Math.min(DashMetrics.desktopLyricsEdgeFadeMax, root.height * DashMetrics.desktopLyricsEdgeFadeHeightRatio));
                    const top = root.contentPadTop;
                    const bottom = root.height - root.contentPadBottom;
                    let fade = 1;
                    if (globalY < top)
                        fade = Math.min(fade, Math.max(0, (globalY - top + zone) / zone));
                    if (visualBottom > bottom)
                        fade = Math.min(fade, Math.max(0, (bottom - visualBottom + zone) / zone));
                    return fade;
                }

                property real currentProgress: isCurrent ? 1 : 0
                property real windowProgress: distance <= 1 ? 1 : 0
                property real neighborOpacity: isCurrent ? 1 : index < 1 ? DashMetrics.desktopLyricsPreviousOpacity : DashMetrics.desktopLyricsNextOpacity

                width: lyricColumn.width
                y: lineData ? root.lineYFor(lyricIndex) : -root.mainZoneHeight * 2
                height: isCurrent ? root.slotHeight : root.mainZoneHeight
                opacity: edgeFade * windowProgress * neighborOpacity
                scale: DashMetrics.desktopLyricsFarScale + (1 - DashMetrics.desktopLyricsFarScale) * currentProgress
                transformOrigin: Item.Center
                layer.enabled: root.hasLyrics && inWindow && !isCurrent
                layer.effect: MultiEffect {
                    blurEnabled: true
                    blurMax: DashMetrics.desktopLyricsBlurMax
                    blur: DashMetrics.desktopLyricsBlur * (1 - lyricLine.currentProgress)
                }

                Behavior on y {
                    enabled: root.animationsEnabled && !root.rebasingWindow
                    NumberAnimation {
                        duration: DashMetrics.desktopLyricsTransitionDuration
                        easing.type: Easing.InOutCubic
                    }
                }
                Behavior on height {
                    enabled: root.animationsEnabled && !root.rebasingWindow
                    NumberAnimation {
                        duration: DashMetrics.desktopLyricsTransitionDuration
                        easing.type: Easing.InOutCubic
                    }
                }
                Behavior on currentProgress {
                    enabled: root.animationsEnabled && !root.rebasingWindow
                    NumberAnimation {
                        duration: DashMetrics.desktopLyricsTransitionDuration
                        easing.type: Easing.InOutCubic
                    }
                }
                Behavior on windowProgress {
                    enabled: root.animationsEnabled && !root.rebasingWindow
                    NumberAnimation {
                        duration: DashMetrics.desktopLyricsTransitionDuration
                        easing.type: Easing.InOutCubic
                    }
                }
                Behavior on neighborOpacity {
                    enabled: root.animationsEnabled && !root.rebasingWindow
                    NumberAnimation {
                        duration: DashMetrics.desktopLyricsTransitionDuration
                        easing.type: Easing.InOutCubic
                    }
                }

                Item {
                    id: mainZone
                    width: parent.width
                    height: root.mainZoneHeight

                    Repeater {
                        model: lyricLine.primaryParts

                        delegate: Item {
                            required property int index
                            required property var modelData

                            width: mainZone.width / Math.max(1, lyricLine.primaryParts.length)
                            height: mainZone.height
                            x: index * width

                            LyricsVocal {
                                anchors.fill: parent
                                controller: root.controller
                                part: modelData
                                accent: modelData.chorus ? MediaAccentService.lyricsGroupAccent : MediaAccentService.lyricsAccents[(modelData.voiceIndex ?? 0) % MediaAccentService.lyricsAccents.length]
                                synced: root.controller.synced
                                following: false
                                distance: lyricLine.isCurrent ? 0 : 1
                                animationsEnabled: root.animationsEnabled
                                smoothHighlight: true
                                inViewport: lyricLine.inWindow && root.hasLyrics
                                desktopStyle: true
                                leadFontSize: root.fontSize
                            }
                        }
                    }
                }

                Column {
                    x: 0
                    y: root.mainZoneHeight - Theme.spacingXXS
                    width: parent.width
                    spacing: Theme.spacingXXS

                    Repeater {
                        model: lyricLine.secondaryParts

                        delegate: LyricsVocal {
                            required property var modelData

                            width: parent.width
                            controller: root.controller
                            part: modelData
                            accent: MediaAccentService.accent
                            synced: root.controller.synced
                            following: false
                            distance: 0
                            animationsEnabled: root.animationsEnabled
                            smoothHighlight: true
                            inViewport: lyricLine.inWindow && root.hasLyrics
                            desktopStyle: true
                            leadFontSize: root.fontSize
                        }
                    }
                }
            }
        }
    }
}
