pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Shapes
import Quickshell
import qs.Common
import qs.DCommon.Widgets
import qs.Widgets
import qs.Services
import qs.Modules.DDash
import "../../../Common/QmlUtils.js" as QmlUtils
import "LyricsModel.js" as LyricsModel

FocusScope {
    id: root
    property var player: null
    property var lyrics: null
    property real radius: DashMetrics.mediaInnerRadius
    property color backgroundColor: DashMetrics.cardColor
    property bool following: true
    property real now: 0
    property int pushedItem: -1
    property bool animateFollow: false
    property var heightCache: ({})

    readonly property var controller: root.lyrics ?? LyricsService.controller
    readonly property bool ready: controller.state === "ready"
    readonly property bool synced: controller.synced
    readonly property bool unsynced: ready && !synced
    readonly property bool hasTranslation: ready && controller.lines.some(line => (line.parts ?? []).some(part => part.secondaryRole === "translation"))
    readonly property bool hasPronunciation: ready && controller.lines.some(line => (line.parts ?? []).some(part => part.secondaryRole === "pronunciation"))
    readonly property bool hasSecondaryLyrics: hasTranslation || hasPronunciation
    readonly property bool showFollow: ready && synced && !following
    readonly property bool animationsEnabled: !Theme.reduceMotion
    readonly property bool sweep: (root.player?.smoothLyrics ?? MediaOptions.defaults.smoothLyrics) && animationsEnabled
    readonly property bool playing: controller.playing
    readonly property real sampleTime: controller.sampleTime
    readonly property string trackKey: controller.trackKey
    readonly property var items: synced ? LyricsModel.buildItems(controller.lines, DashMetrics.lyricsBreakGap) : LyricsModel.plainItems(controller.plainLines)
    readonly property int trackedCentre: synced ? LyricsModel.centreItem(items, sampleTime, controller.followIndex) : -1
    property int centreItem: -1
    property real centreTime: -Infinity
    // Only a word sweep or a break moves between the controller's cue ticks.
    readonly property bool needsClock: {
        const item = items[centreItem];
        if (!item)
            return false;
        if (item.kind === "break")
            return true;
        return sweep && item.group.parts.some(part => part.w.length > 0);
    }
    readonly property bool userScrolling: transcript.isUserScrolling || transcript.dragging
    readonly property real shapeInset: Math.ceil(Math.min(radius, width / 2, height / 2) * (1 - Math.SQRT1_2))
    readonly property bool compact: content.height < Theme.listItemTwoLineHeight * 2
    readonly property real breakSize: Math.round(leadFontSize * DashMetrics.lyricsBreakIndicatorScale)
    readonly property real leadFontSize: Math.round(Math.max(Theme.fontSizeXLarge, Math.min(Theme.fontSizeDisplay, transcript.height / DashMetrics.lyricsLeadHeightDivisor, transcript.width / DashMetrics.lyricsLeadWidthDivisor)))
    // The ends leave room for half a single row line, so scrolling stops with the first or last line centred.
    readonly property real endPadding: synced ? Math.max(0, transcript.height / 2 - (leadFontMetrics.lineHeight + Theme.spacingS * 2) / 2) : Theme.spacingS
    readonly property real edgeFade: Math.min(transcript.height * DashMetrics.lyricsEdgeFadeRatio, DashMetrics.lyricsEdgeFadeMax)
    readonly property string message: {
        switch (controller.state) {
        case "instrumental":
            return I18n.tr("Instrumental", "Track has no lyrics because it is instrumental");
        case "error":
            return I18n.tr("Unavailable");
        case "none":
            return I18n.tr("No results");
        }
        return "";
    }

    activeFocusOnTab: true
    Accessible.role: Accessible.Pane
    Accessible.name: I18n.tr("Lyrics", "Media player lyrics button")
    // A position correction or a floored resume can set the clock back a second just after the view
    // moved on, which would scroll back to the previous row and forward again a moment later.
    onTrackedCentreChanged: {
        const backstep = synced && trackedCentre >= 0 && trackedCentre === centreItem - 1;
        if (backstep && sampleTime < centreTime && centreTime - sampleTime < DashMetrics.lyricsFollowBackstepSlack)
            return;
        centreTime = sampleTime;
        centreItem = trackedCentre;
    }
    onCentreItemChanged: requestFollow(true)
    Component.onCompleted: centreItem = trackedCentre
    onItemsChanged: {
        pushedItem = -1;
        centreTime = -Infinity;
        centreItem = trackedCentre;
        requestFollow(false);
    }
    onReadyChanged: requestFollow(false)
    onWidthChanged: requestFollow(false)
    onHeightChanged: requestFollow(false)
    onLeadFontSizeChanged: requestFollow(false)
    onSampleTimeChanged: {
        if (!clock.running)
            now = sampleTime;
    }
    onTrackKeyChanged: {
        if (controller.holdsSong())
            return;
        following = true;
        transcript.stopMomentum();
        transcript.positionViewAtBeginning();
        requestFollow(false);
    }
    onUserScrollingChanged: {
        if (userScrolling)
            browse();
    }

    onVisibleChanged: {
        if (!visible)
            return;
        pushedItem = -1;
        requestFollow(false);
    }

    Connections {
        target: root.controller
        function onShowTranslationChanged() {
            root.heightCache = {};
            root.settleRows();
            root.requestFollow(false);
        }
        function onShowPronunciationChanged() {
            root.heightCache = {};
            root.settleRows();
            root.requestFollow(false);
        }
    }

    LyricsSubscription {
        active: root.visible && (root.player?.live ?? true) && !root.lyrics
    }

    Binding {
        target: root.player
        when: root.player !== null
        property: "lyricsFocusTarget"
        value: root
        restoreMode: Binding.RestoreBindingOrValue
    }

    function browse() {
        following = false;
        scrollSpring.snapTo(transcript.contentY);
        settleRows();
    }

    function resume() {
        following = true;
        forceActiveFocus(Qt.OtherFocusReason);
        requestFollow(true);
    }

    function requestFollow(animate) {
        animateFollow = animate && (followTimer.running ? animateFollow : true);
        followTimer.restart();
    }

    function settleRows() {
        for (const row of transcript.contentItem.children) {
            if (row.settle)
                row.settle();
        }
    }

    // The view snaps to the new centre and every row is pushed back by the same distance, so the
    // rows can catch up one after another: the new line leads and the others follow outwards.
    function followCurrent() {
        const animate = animateFollow && animationsEnabled && pushedItem >= 0;
        animateFollow = false;
        if (!root.visible || !ready || !synced || !following || transcript.count === 0)
            return;
        const centre = Math.max(0, centreItem);
        const jump = Math.abs(centre - pushedItem) > 1;
        pushedItem = centre;
        // A scroll on its way retargets to the active line on every step.
        if (scrollSpring.running)
            return;
        transcript.stopMomentum();
        transcript.forceLayout();
        heightCache = {};
        const target = Math.round(centreOffset(centre));
        const delta = target - transcript.contentY;
        if (delta === 0)
            return;
        // Rows far off are only laid out by moving there, so a jump lets the view place them.
        if (!animate && Math.abs(delta) > transcript.height) {
            settleRows();
            transcript.positionViewAtIndex(centre, ListView.Center);
            return;
        }
        // Further than a view away the rows cannot catch up one by one, so the view scrolls there.
        if (animate && Math.abs(delta) > transcript.height) {
            settleRows();
            scrollSpring.snapTo(transcript.contentY);
            scrollSpring.retarget(target);
            return;
        }
        transcript.contentY = target;
        if (!animate) {
            settleRows();
            return;
        }
        transcript.forceLayout();
        for (const row of transcript.contentItem.children) {
            if (!row.push || row.index < 0)
                continue;
            const lag = Math.abs(centre - row.index);
            row.push(delta, jump ? 0 : Math.min(lag, DashMetrics.lyricsTrackMaxPush) * row.moveDuration * DashMetrics.lyricsTrackPushShare);
        }
    }

    function visiblePartsFor(parts) {
        return parts.filter(part => !part.secondaryRole || (part.secondaryRole === "translation" ? controller.showTranslation : controller.showPronunciation));
    }

    // The same sum a row makes of its height, so a line without a row is placed exactly.
    function itemHeight(index) {
        const item = items[index];
        if (!item)
            return 0;
        const layouts = item.kind === "line" ? LyricsModel.partLayouts(visiblePartsFor(item.group.parts), transcript.width, leadFontMetrics, backgroundFontMetrics, Theme.spacingXS, rubyFontMetrics) : [];
        return LyricsModel.rowHeight(item, layouts, breakSize, Theme.spacingS, Theme.spacingXS);
    }

    // Counted from the row in the middle of the view, which is always laid out for real. The view
    // keeps far off rows such as the first one at a guessed y, and lines without a row have none.
    function centreOffset(centre) {
        let anchor = transcript.itemAtIndex(transcript.indexAt(transcript.width / 2, transcript.contentY + transcript.height / 2));
        if (!anchor)
            anchor = transcript.itemAtIndex(Math.max(0, centreItem));
        if (!anchor)
            return transcript.contentY;
        let y = anchor.y;
        if (centre > anchor.index) {
            for (let i = anchor.index; i < centre; i++)
                y += cachedHeight(i) + transcript.spacing;
        } else {
            for (let i = centre; i < anchor.index; i++)
                y -= cachedHeight(i) + transcript.spacing;
        }
        return y + cachedHeight(centre) / 2 - transcript.height / 2;
    }

    function cachedHeight(index) {
        if (!(index in heightCache))
            heightCache[index] = itemHeight(index);
        return heightCache[index];
    }

    function scrollBy(amount) {
        browse();
        transcript.stopMomentum();
        transcript.contentY = Math.max(transcript.originY, Math.min(transcript.maximumContentY, transcript.contentY + amount));
    }

    function openDisplayMenu(anchor) {
        const window = root.QsWindow.window;
        const pos = QmlUtils.screenPointOf(window, anchor, 0, 0);
        if (!pos)
            return;
        const above = pos.y - displayMenu.effectiveMenuHeight - Theme.spacingS;
        const y = above >= Theme.spacingS ? above : pos.y + anchor.height + Theme.spacingS;
        displayMenu.open(window.screen, pos.x, y, false);
    }

    Keys.onPressed: event => {
        switch (event.key) {
        case Qt.Key_Up:
            scrollBy(-Theme.listItemHeight);
            break;
        case Qt.Key_Down:
            scrollBy(Theme.listItemHeight);
            break;
        case Qt.Key_PageUp:
            scrollBy(-transcript.height);
            break;
        case Qt.Key_PageDown:
            scrollBy(transcript.height);
            break;
        case Qt.Key_Home:
            browse();
            transcript.stopMomentum();
            transcript.positionViewAtBeginning();
            break;
        case Qt.Key_End:
            browse();
            transcript.stopMomentum();
            transcript.positionViewAtEnd();
            break;
        default:
            return;
        }
        event.accepted = true;
    }

    // A spring keeps its speed when the active line changes on the way, so the scroll bends towards
    // the new line instead of starting over.
    SpringMotion {
        id: scrollSpring
        stiffness: DashMetrics.lyricsScrollStiffness
        damping: DashMetrics.lyricsScrollDamping
        positionEpsilon: DashMetrics.lyricsScrollSettleDistance
        velocityEpsilon: DashMetrics.lyricsScrollSettleSpeed
        onValueChanged: {
            if (!running)
                return;
            transcript.contentY = Math.round(value);
            retarget(root.centreOffset(Math.max(0, root.centreItem)));
        }
    }

    Timer {
        id: followTimer
        interval: 0
        onTriggered: root.followCurrent()
    }

    FrameAnimation {
        id: clock
        running: root.visible && (root.player?.live ?? true) && root.ready && root.synced && root.playing && root.needsClock
        onTriggered: root.now = root.controller.shownTime()
        onRunningChanged: root.now = root.controller.shownTime()
    }

    Rectangle {
        anchors.fill: parent
        radius: root.radius
        color: root.backgroundColor
        antialiasing: true
    }

    LineMeasure {
        id: leadFontMetrics
        font.pixelSize: root.leadFontSize
        font.weight: Theme.fontWeightBold
    }

    LineMeasure {
        id: backgroundFontMetrics
        font.pixelSize: Math.round(root.leadFontSize * Theme.fontSizeLarge / Theme.fontSizeXLarge)
        font.weight: Theme.fontWeightMedium
    }

    LineMeasure {
        id: rubyFontMetrics
        font.pixelSize: Math.max(10, Math.round(root.leadFontSize * 0.44))
        font.weight: Theme.fontWeightMedium
    }

    // Rows are measured by the same text type that draws them, so a row never comes out wider than it was laid out.
    component LineMeasure: Item {
        id: measure
        property alias font: probe.font
        readonly property real lineHeight: metrics.height

        visible: false

        function advanceWidth(text) {
            probe.text = text;
            return probe.implicitWidth;
        }

        StyledText {
            id: probe
            visible: false
            wrapMode: Text.NoWrap
            elide: Text.ElideNone
        }

        FontMetrics {
            id: metrics
            font: probe.font
        }
    }

    Item {
        id: content
        anchors.fill: parent
        anchors.margins: Math.max(0, root.shapeInset - Theme.spacingM)

        HoverHandler {
            id: displayHover
            acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
        }

        StyledText {
            id: heading
            anchors.top: parent.top
            anchors.topMargin: Theme.spacingM
            anchors.horizontalCenter: parent.horizontalCenter
            width: parent.width - Theme.spacingM * 2
            text: I18n.tr("Unsynced", "Lyrics have no timestamps")
            color: Theme.onSurfaceVariant
            font.pixelSize: Theme.fontSizeSmall
            horizontalAlignment: Text.AlignHCenter
            visible: root.unsynced && !root.compact
        }

        Item {
            id: viewport

            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: heading.visible ? heading.bottom : parent.top
            anchors.bottom: parent.bottom
            anchors.margins: Theme.spacingM
            visible: root.ready
            opacity: root.ready ? 1 : 0

            Behavior on opacity {
                enabled: root.animationsEnabled
                NumberAnimation {
                    duration: Theme.expressiveDurations.expressiveEffects
                    easing.type: Easing.BezierSpline
                    easing.bezierCurve: Theme.expressiveCurves.expressiveEffects
                }
            }

            DListView {
                id: transcript

                anchors.fill: parent
                fadeEdges: false
                showScrollBar: false
                clip: true
                reuseItems: true
                cacheBuffer: Math.max(0, Math.round(height / 2))
                model: root.items
                add: null
                remove: null
                displaced: null
                move: null
                onCountChanged: root.requestFollow(false)
                // A row still incubating when a loader drops the overlay logs a failed delegate.
                Component.onDestruction: model = null
                header: Item {
                    width: transcript.width
                    height: root.endPadding
                }
                footer: Item {
                    id: footer

                    width: transcript.width
                    height: Math.max(root.endPadding, credits.implicitHeight + Theme.spacingM * 2)

                    Row {
                        id: credits
                        anchors.top: parent.top
                        anchors.topMargin: Theme.spacingM
                        anchors.horizontalCenter: parent.horizontalCenter
                        spacing: Theme.spacingXS

                        CreditLink {
                            id: sourceCredit
                            maxWidth: footer.width
                            text: root.controller.attributionName
                            url: root.controller.attributionUrl
                            tooltip: root.controller.attributionText || root.controller.attributionUrl
                        }

                        StyledText {
                            id: creditSeparator
                            visible: contributorCredit.visible
                            text: "·"
                            color: Theme.outline
                            font.pixelSize: Theme.fontSizeSmall
                        }

                        CreditLink {
                            id: contributorCredit
                            visible: root.controller.attributionContributor !== ""
                            maxWidth: footer.width - sourceCredit.width - creditSeparator.width - credits.spacing * 2
                            text: I18n.tr("by %1", "author attribution").arg(root.controller.attributionContributor)
                            url: root.controller.attributionContributorUrl
                            tooltip: url
                        }
                    }
                }

                delegate: LyricsLine {
                    id: line

                    required property var modelData
                    readonly property bool live: Math.abs(index - root.centreItem) <= 1
                    // Faded per row rather than through a layer over the view, so a sung word only repaints its own row.
                    readonly property real edgeDistance: Math.min(y + height / 2 - transcript.contentY, transcript.contentY + transcript.height - y - height / 2)

                    width: transcript.width
                    opacity: root.synced && root.edgeFade > 0 ? Math.max(0, Math.min(1, edgeDistance / root.edgeFade)) : 1
                    item: modelData
                    controller: root.controller
                    clock: {
                        if (!root.synced)
                            return -1;
                        if (line.live)
                            return root.now;
                        return line.index < root.centreItem ? Infinity : -1;
                    }
                    promoted: root.synced && index === root.centreItem
                    synced: root.synced
                    following: root.following
                    playing: root.playing
                    sweep: root.sweep
                    animationsEnabled: root.animationsEnabled
                    leadFontSize: root.leadFontSize
                    leadMetrics: leadFontMetrics
                    breakSize: root.breakSize
                    backgroundMetrics: backgroundFontMetrics
                    rubyMetrics: rubyFontMetrics
                    onActivated: {
                        root.resume();
                        if (line.item.kind === "break")
                            root.controller.seekToTime(line.item.t);
                        else
                            root.controller.seekToLine(line.item.line);
                    }
                }
            }
        }

        DButton {
            id: followButton
            focusRingColor: MediaAccentService.focusRing
            objectName: "followPlayback"
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom: parent.bottom
            anchors.bottomMargin: Theme.spacingL
            buttonHeight: Theme.buttonHeightXS
            maximumWidth: Math.max(0, parent.width - Theme.spacingM * 2)
            wrapText: true
            visible: root.showFollow
            text: root.compact ? "" : I18n.tr("Follow playback", "Resume automatic scrolling of lyrics")
            Accessible.name: I18n.tr("Follow playback", "Resume automatic scrolling of lyrics")
            tooltipText: root.compact ? Accessible.name : ""
            iconName: "my_location"
            backgroundColor: MediaAccentService.accentContainer
            textColor: MediaAccentService.onAccentContainer
            onClicked: root.resume()
        }

        DIconButton {
            id: displayButton
            objectName: "lyricsDisplayOptions"
            anchors.left: parent.left
            anchors.bottom: parent.bottom
            anchors.leftMargin: Theme.spacingM
            anchors.bottomMargin: Theme.spacingM
            visible: root.ready && root.hasSecondaryLyrics
            opacity: displayHover.hovered || visualFocus || displayMenu.visible ? 1 : 0
            buttonSize: Theme.buttonHeightXS
            iconSize: Theme.iconSizeSmall
            variant: "tonal"
            iconName: "translate"
            containerColor: MediaAccentService.accentContainer
            contentColor: MediaAccentService.onAccentContainer
            focusRingColor: MediaAccentService.focusRing
            tooltipText: I18n.tr("Lyrics display options")
            tooltipSide: "top"
            Accessible.name: tooltipText

            Behavior on opacity {
                enabled: root.animationsEnabled
                NumberAnimation {
                    duration: Theme.expressiveDurations.expressiveEffects
                    easing.type: Easing.BezierSpline
                    easing.bezierCurve: Theme.expressiveCurves.expressiveEffects
                }
            }

            onClicked: root.openDisplayMenu(this)
        }

        DContextMenu {
            id: displayMenu
            layerNamespace: "dms:lyrics-display-options"
            keyboardNavigable: true
            menuItems: [
                root.hasTranslation ? {
                    type: "item",
                    icon: "translate",
                    text: root.controller.showTranslation ? I18n.tr("Hide translation") : I18n.tr("Show translation"),
                    trailingIcon: root.controller.showTranslation ? "check" : "",
                    keepOpen: true,
                    action: () => {
                        const show = !root.controller.showTranslation;
                        root.controller.showTranslation = show;
                        if (show)
                            root.controller.showPronunciation = false;
                    }
                } : null,
                root.hasPronunciation ? {
                    type: "item",
                    icon: "record_voice_over",
                    text: root.controller.showPronunciation ? I18n.tr("Hide pronunciation") : I18n.tr("Show pronunciation"),
                    trailingIcon: root.controller.showPronunciation ? "check" : "",
                    keepOpen: true,
                    action: () => {
                        const show = !root.controller.showPronunciation;
                        root.controller.showPronunciation = show;
                        if (show)
                            root.controller.showTranslation = false;
                    }
                } : null
            ].filter(item => item !== null)
        }

        Loader {
            anchors.centerIn: viewport
            active: opacity > 0
            opacity: root.controller.pending ? 1 : 0

            Behavior on opacity {
                enabled: root.animationsEnabled
                NumberAnimation {
                    duration: Theme.expressiveDurations.expressiveEffects
                    easing.type: Easing.BezierSpline
                    easing.bezierCurve: Theme.expressiveCurves.expressiveEffects
                }
            }

            sourceComponent: DLoadingIndicator {
                contained: true
                containerColor: MediaAccentService.accentContainer
                color: MediaAccentService.onAccentContainer
                Accessible.role: Accessible.ProgressBar
                Accessible.name: I18n.tr("Loading...")
            }
        }

        Column {
            id: statusColumn

            readonly property bool shown: !root.ready && root.message !== ""

            anchors.centerIn: parent
            width: parent.width - Theme.spacingL * 2
            spacing: Theme.spacingM
            visible: opacity > 0
            opacity: shown ? 1 : 0

            Behavior on opacity {
                enabled: root.animationsEnabled
                NumberAnimation {
                    duration: Theme.expressiveDurations.expressiveEffects
                    easing.type: Easing.BezierSpline
                    easing.bezierCurve: Theme.expressiveCurves.expressiveEffects
                }
            }

            Loader {
                anchors.horizontalCenter: parent.horizontalCenter
                width: Theme.iconSizeLarge * 1.5
                height: width
                active: statusColumn.visible
                Accessible.ignored: true
                sourceComponent: statusMorphShape
            }

            StyledText {
                width: parent.width
                text: root.message
                color: Theme.onSurfaceVariant
                font.pixelSize: Theme.fontSizeMedium
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WrapAtWordBoundaryOrAnywhere
            }

            DButton {
                focusRingColor: MediaAccentService.focusRing
                anchors.horizontalCenter: parent.horizontalCenter
                text: I18n.tr("Retry")
                visible: root.controller.state === "error"
                onClicked: root.controller.request()
            }
        }
    }

    Component {
        id: statusMorphShape

        Item {
            id: statusShape

            readonly property string stateKey: root.controller.state
            readonly property string targetShape: stateKey === "none" ? "cookie9" : stateKey === "instrumental" ? "clover4" : "sunny"
            readonly property color badgeColor: stateKey === "error" ? Theme.errorContainer : MediaAccentService.accentSecondaryContainer
            readonly property color glyphColor: stateKey === "error" ? Theme.onErrorContainer : MediaAccentService.onAccentSecondaryContainer
            property string fromShape: "circle"
            property string currentShape: targetShape
            property real morphProgress: root.animationsEnabled ? 0 : 1
            property real glyphScale: root.animationsEnabled ? 0.72 : 1
            property bool completed: false

            function triggerMorph(nextShape) {
                fromShape = currentShape;
                currentShape = nextShape;
                if (!root.animationsEnabled) {
                    enterAnim.stop();
                    morphProgress = 1;
                    glyphScale = 1;
                    return;
                }
                enterAnim.restart();
            }

            onTargetShapeChanged: {
                if (completed)
                    triggerMorph(targetShape);
            }

            Component.onCompleted: {
                completed = true;
                currentShape = targetShape;
                if (root.animationsEnabled)
                    enterAnim.restart();
            }

            ParallelAnimation {
                id: enterAnim

                NumberAnimation {
                    target: statusShape
                    property: "morphProgress"
                    from: 0
                    to: 1
                    duration: Theme.expressiveDurations.expressiveDefaultSpatial
                    easing.type: Easing.BezierSpline
                    easing.bezierCurve: Theme.expressiveCurves.expressiveDefaultSpatial
                }

                NumberAnimation {
                    target: statusShape
                    property: "glyphScale"
                    from: 0.72
                    to: 1
                    duration: Theme.expressiveDurations.expressiveDefaultSpatial
                    easing.type: Easing.BezierSpline
                    easing.bezierCurve: Theme.expressiveCurves.expressiveDefaultSpatial
                }
            }

            MorphShape {
                anchors.fill: parent
                fromShape: statusShape.fromShape
                toShape: statusShape.currentShape
                color: statusShape.badgeColor
                progress: statusShape.morphProgress

                Behavior on color {
                    enabled: root.animationsEnabled
                    ColorAnimation {
                        duration: Theme.expressiveDurations.expressiveEffects
                        easing.type: Easing.BezierSpline
                        easing.bezierCurve: Theme.expressiveCurves.expressiveEffects
                    }
                }
            }

            component VectorGlyph: Shape {
                anchors.fill: parent
                preferredRendererType: Shape.CurveRenderer
            }

            // Self-drawn 24x24 semantic vector shapes (avoid Material icon font glyphs).
            Item {
                anchors.centerIn: parent
                width: 24
                height: 24
                scale: (Theme.iconSize / 24) * statusShape.glyphScale

                // "none": magnifying glass with diagonal slash
                VectorGlyph {
                    visible: statusShape.stateKey === "none"

                    ShapePath {
                        fillColor: "transparent"
                        strokeColor: statusShape.glyphColor
                        strokeWidth: 2.0
                        capStyle: ShapePath.RoundCap
                        joinStyle: ShapePath.RoundJoin

                        PathAngleArc {
                            centerX: 10.5
                            centerY: 10.5
                            radiusX: 5.0
                            radiusY: 5.0
                            startAngle: 0
                            sweepAngle: 360
                        }
                    }

                    ShapePath {
                        fillColor: "transparent"
                        strokeColor: statusShape.glyphColor
                        strokeWidth: 2.0
                        capStyle: ShapePath.RoundCap
                        startX: 14.1
                        startY: 14.1

                        PathLine {
                            x: 19.0
                            y: 19.0
                        }
                    }

                    ShapePath {
                        fillColor: "transparent"
                        strokeColor: statusShape.glyphColor
                        strokeWidth: 2.0
                        capStyle: ShapePath.RoundCap
                        startX: 17.0
                        startY: 5.0

                        PathLine {
                            x: 5.0
                            y: 17.0
                        }
                    }
                }

                // "instrumental": beamed eighth notes
                VectorGlyph {
                    visible: statusShape.stateKey === "instrumental"

                    ShapePath {
                        fillColor: statusShape.glyphColor
                        strokeColor: "transparent"

                        PathAngleArc {
                            centerX: 7.8
                            centerY: 17.6
                            radiusX: 2.6
                            radiusY: 2.1
                            startAngle: 0
                            sweepAngle: 360
                        }
                    }

                    ShapePath {
                        fillColor: statusShape.glyphColor
                        strokeColor: "transparent"

                        PathAngleArc {
                            centerX: 15.8
                            centerY: 15.6
                            radiusX: 2.6
                            radiusY: 2.1
                            startAngle: 0
                            sweepAngle: 360
                        }
                    }

                    ShapePath {
                        fillColor: "transparent"
                        strokeColor: statusShape.glyphColor
                        strokeWidth: 1.9
                        capStyle: ShapePath.RoundCap
                        startX: 9.8
                        startY: 17.3

                        PathLine {
                            x: 9.8
                            y: 7.6
                        }
                    }

                    ShapePath {
                        fillColor: "transparent"
                        strokeColor: statusShape.glyphColor
                        strokeWidth: 1.9
                        capStyle: ShapePath.RoundCap
                        startX: 17.8
                        startY: 15.3

                        PathLine {
                            x: 17.8
                            y: 5.6
                        }
                    }

                    ShapePath {
                        fillColor: statusShape.glyphColor
                        strokeColor: statusShape.glyphColor
                        strokeWidth: 2.6
                        capStyle: ShapePath.RoundCap
                        joinStyle: ShapePath.RoundJoin
                        startX: 9.8
                        startY: 7.6

                        PathLine {
                            x: 17.8
                            y: 5.6
                        }
                    }
                }

                // "error": rounded alert triangle with exclamation mark
                VectorGlyph {
                    visible: statusShape.stateKey === "error"

                    ShapePath {
                        fillColor: "transparent"
                        strokeColor: statusShape.glyphColor
                        strokeWidth: 1.9
                        capStyle: ShapePath.RoundCap
                        joinStyle: ShapePath.RoundJoin
                        startX: 12.0
                        startY: 5.0

                        PathLine {
                            x: 18.9
                            y: 17.6
                        }
                        PathLine {
                            x: 5.1
                            y: 17.6
                        }
                        PathLine {
                            x: 12.0
                            y: 5.0
                        }
                    }

                    ShapePath {
                        fillColor: "transparent"
                        strokeColor: statusShape.glyphColor
                        strokeWidth: 2.0
                        capStyle: ShapePath.RoundCap
                        startX: 12.0
                        startY: 9.0

                        PathLine {
                            x: 12.0
                            y: 12.3
                        }
                    }

                    ShapePath {
                        fillColor: statusShape.glyphColor
                        strokeColor: "transparent"

                        PathAngleArc {
                            centerX: 12.0
                            centerY: 14.9
                            radiusX: 1.0
                            radiusY: 1.0
                            startAngle: 0
                            sweepAngle: 360
                        }
                    }
                }
            }
        }
    }

    component CreditLink: StyledText {
        id: link

        property real maxWidth
        property string url
        property string tooltip

        width: Math.min(implicitWidth, maxWidth)
        color: Theme.outline
        font.pixelSize: Theme.fontSizeSmall
        elide: Text.ElideRight

        StateLayer {
            anchors.fill: parent
            anchors.margins: -Theme.spacingXS
            cornerRadius: Theme.cornerRadius
            stateColor: Theme.outline
            visible: link.url !== ""
            tooltipText: link.tooltip
            onClicked: Qt.openUrlExternally(link.url)
        }
    }
}
