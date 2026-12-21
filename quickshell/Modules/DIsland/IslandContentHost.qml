pragma ComponentBehavior: Bound

import QtQuick
import qs.Common
import qs.Modules.DIsland.Activities

Item {
    id: root
    x: snap(parent.x) - parent.x
    y: snap(parent.y) - parent.y
    width: snap(parent.x + parent.width) - snap(parent.x)
    height: snap(parent.y + parent.height) - snap(parent.y)
    clip: true

    required property var controller
    required property real islandX
    required property real islandY
    required property real hostWidth
    required property real hostHeight
    required property real dpr
    required property real springTimeConstantMs
    required property real morphProgress
    required property bool expanded
    required property bool pointerInside
    required property string activityId
    // The colour painted behind the faces, so edge fades blend into it.
    required property color surfaceColor
    property bool freeMode: false
    property Component compactFaceOverride: null
    // Hosted islands fold the slot anchor into every target; the face must pin to the same resolved slot.
    property var resolveTarget: target => target
    // Embedded sheets grow by this on the near edge; the face keeps its content size below the fold.
    property real expandedInset: 0
    property color foreground: Theme.surfaceText
    required property Component liveCompactComponent
    required property Component liveExpandedComponent
    required property Component homeCompactComponent
    required property Component homeExpandedComponent
    required property Component mediaCompactComponent
    required property Component mediaExpandedComponent
    required property Component launcherCompactComponent
    required property Component launcherExpandedComponent
    required property Component controlCenterCompactComponent
    required property Component controlCenterExpandedComponent
    required property Component wallpaperCompactComponent
    required property Component wallpaperExpandedComponent
    required property Component weatherCompactComponent
    required property Component weatherExpandedComponent
    required property Component wellbeingCompactComponent
    required property Component wellbeingExpandedComponent
    required property Component systemCompactComponent
    required property Component systemExpandedComponent
    required property Component notificationCompactComponent
    required property Component notificationExpandedComponent
    required property Component notificationCenterCompactComponent
    required property Component notificationCenterExpandedComponent
    required property Component clipboardCompactComponent
    required property Component clipboardExpandedComponent
    required property Component powerMenuCompactComponent
    required property Component powerMenuExpandedComponent
    required property Component profilesCompactComponent
    required property Component profilesExpandedComponent

    readonly property real compactFade: root.fadeCompact(root.morphProgress)
    readonly property real expandedFade: root.fadeExpanded(root.morphProgress)
    readonly property real directExpandedFade: root.fadeDirectExpanded(root.morphProgress)
    readonly property real outgoingCompactFade: root.fadeCompact(root.outgoingMorph)
    readonly property real outgoingExpandedFade: root.fadeExpanded(root.outgoingMorph)
    readonly property bool mediaSurfaceActive: root.surfaceActive("media")
    readonly property bool systemSurfaceActive: root.controller.systemActivities.some(id => root.surfaceActive(id))
    // Pinned to the compact target's slot like the faces, so the slots hold still while the island morphs.
    readonly property var stableTarget: root.freeMode ? root.controller.compactTarget : root.resolveTarget(root.controller.compactTarget)
    readonly property real stableSpan: root.controller.isVertical ? stableTarget.height : stableTarget.width
    readonly property real stableStart: root.freeMode ? ((root.controller.isVertical ? height : width) - stableSpan) / 2 : root.snap(root.slotAlong(stableTarget)) - root.snap(root.controller.isVertical ? root.islandY : root.islandX)

    component StableSlots: IslandActivitySlots {
        property real start: 0
        controller: root.controller
        foreground: root.foreground
        width: implicitWidth
        height: implicitHeight
        x: controller.isVertical ? (parent.width - width) / 2 : root.stableStart + start
        y: controller.isVertical ? root.stableStart + start : (parent.height - height) / 2
        opacity: root.compactFade
        visible: occupied && opacity > 0.001
        enabled: opacity >= 0.5
    }

    StableSlots {
        position: "left"
    }
    StableSlots {
        position: "center"
        start: root.controller.stableSlotLengths.left
    }
    StableSlots {
        position: "right"
        start: root.stableSpan - root.controller.stableSlotLengths.right
    }

    function systemOpacity(opacityFor) {
        const incoming = root.controller.isSystemActivity(root.renderedActivity) ? opacityFor(root.renderedActivity) : 0;
        const outgoing = root.controller.isSystemActivity(root.outgoingActivity) ? opacityFor(root.outgoingActivity) : 0;
        return Math.max(incoming, outgoing);
    }

    property string renderedActivity: "home"
    property string outgoingActivity: ""
    property real activityFade: 1
    property real outgoingMorph: 0
    property string collapsingActivity: ""
    property bool homeExpandedTouched: false
    property bool mediaExpandedTouched: false

    Keys.onEscapePressed: root.controller.requestCollapse()

    function fadeCompact(morph) {
        return 1 - Math.max(0, Math.min(1, morph / 0.34));
    }

    function fadeExpanded(morph) {
        return Math.max(0, Math.min(1, (morph - 0.22) / 0.42));
    }

    function fadeDirectExpanded(morph) {
        return Math.max(0, Math.min(1, (morph - 0.06) / 0.28));
    }

    function expandedFadeFor(activity, morph, fallbackFade) {
        if (!root.controller.isDestination(activity))
            return fallbackFade;
        return morph === root.morphProgress ? root.directExpandedFade : root.fadeDirectExpanded(morph);
    }

    function surfaceActive(activity) {
        return root.renderedActivity === activity || root.outgoingActivity === activity;
    }

    function compactFaceActive(activity) {
        return root.surfaceActive(activity) && (!root.controller.isDestination(activity) || (!root.expanded && root.morphProgress <= 0.001));
    }

    function expandedFaceActive(activity) {
        return root.controller.visualsRequested(activity) || root.collapsingActivity === activity;
    }

    function compactOpacity(activity) {
        if (root.controller.isDestination(activity) && (root.expanded || root.morphProgress > 0.001))
            return 0;
        const incoming = root.renderedActivity === activity ? root.activityFade * root.compactFade : 0;
        const outgoing = root.outgoingActivity === activity && root.collapsingActivity === "" ? (1 - root.activityFade) * root.outgoingCompactFade : 0;
        return Math.max(incoming, outgoing);
    }

    function expandedOpacity(activity) {
        if (root.collapsingActivity !== "")
            return activity === root.collapsingActivity ? root.expandedFadeFor(activity, root.morphProgress, root.expandedFade) : 0;
        const incomingFade = root.expandedFadeFor(activity, root.morphProgress, root.expandedFade);
        const outgoingFade = root.expandedFadeFor(root.outgoingActivity, root.outgoingMorph, root.outgoingExpandedFade);
        const incoming = (root.expanded || root.outgoingActivity === "") && root.renderedActivity === activity ? root.activityFade * incomingFade : 0;
        const outgoing = root.outgoingActivity === activity ? (1 - root.activityFade) * outgoingFade : 0;
        return Math.max(incoming, outgoing);
    }

    readonly property var focusableFaces: ({
            "live": liveExpandedLoader,
            "home": homeExpandedLoader,
            "media": mediaExpandedLoader,
            "launcher": launcherExpandedLoader,
            "wallpaper": wallpaperExpandedLoader,
            "weather": weatherExpandedLoader,
            "wellbeing": wellbeingExpandedLoader,
            "notificationcenter": notificationCenterExpandedLoader,
            "clipboard": clipboardExpandedLoader,
            "powermenu": powerMenuExpandedLoader,
            "profiles": profilesExpandedLoader,
            "controlcenter": controlCenterExpandedLoader
        })

    // Faces load async and stay disabled until half faded in, so ExpandedFace calls this again on each ready edge.
    function requestActivityFocus() {
        if (!root.controller.keyboardDismissRequested)
            return;
        const face = root.focusableFaces[root.activityId];
        if (!face?.enabled || !face.item || face.item.activeFocus)
            return;
        face.item.focusFace?.();
    }

    function latchHomeExpanded() {
        if (!homeExpandedTouched && expanded && activityId === "home")
            homeExpandedTouched = true;
        if (!mediaExpandedTouched && mediaSurfaceActive && expanded && activityId === "media")
            mediaExpandedTouched = true;
    }

    onMediaSurfaceActiveChanged: {
        if (!mediaSurfaceActive) {
            mediaExpandedTouched = false;
            return;
        }
        if (pointerInside || (expanded && activityId === "media"))
            mediaExpandedTouched = true;
    }

    onPointerInsideChanged: {
        if (root.pointerInside) {
            root.homeExpandedTouched = true;
            if (root.mediaSurfaceActive)
                root.mediaExpandedTouched = true;
        }
    }

    function clearCollapseState() {
        if (collapsingActivity === "")
            return;
        if (outgoingActivity === collapsingActivity)
            outgoingActivity = "";
        collapsingActivity = "";
    }

    function cutToActivity(nextActivity, collapsing) {
        activityTransition.stop();
        collapsingActivity = collapsing;
        outgoingMorph = 0;
        outgoingActivity = collapsing;
        renderedActivity = nextActivity;
        activityFade = 1;
    }

    onExpandedChanged: {
        latchHomeExpanded();
        if (expanded)
            clearCollapseState();
    }

    onMorphProgressChanged: {
        if (collapsingActivity !== "" && morphProgress <= 0.001)
            clearCollapseState();
    }

    onActivityIdChanged: {
        latchHomeExpanded();
        if (activityId === renderedActivity)
            return;
        const leaving = collapsingActivity || renderedActivity;
        // Shortcuts and collapses transition between idle and sheet without crossfading through HomeExpanded.
        if (root.controller.isDestination(activityId) && (!expanded || morphProgress <= 0.22 || leaving === "home" || leaving === "media" || collapsingActivity !== "")) {
            cutToActivity(activityId, "");
            return;
        }
        if (!expanded && leaving !== activityId && (morphProgress > 0.001 || root.controller.isDestination(leaving))) {
            cutToActivity(activityId, morphProgress > 0.001 ? leaving : "");
            return;
        }
        clearCollapseState();
        outgoingMorph = morphProgress;
        outgoingActivity = renderedActivity;
        renderedActivity = activityId;
        activityFade = 0;
        activityTransition.restart();
    }

    SequentialAnimation {
        id: activityTransition

        PauseAnimation {
            duration: Math.round(root.springTimeConstantMs)
        }

        NumberAnimation {
            target: root
            property: "activityFade"
            to: 1
            duration: Math.round(root.springTimeConstantMs * 3)
            easing.type: Easing.OutCubic
        }

        ScriptAction {
            script: root.outgoingActivity = ""
        }
    }

    function snap(value) {
        return Theme.snap(value, root.dpr);
    }

    // Where a resolved target sits at rest, in host coordinates.
    function slotAlong(target) {
        return root.controller.isVertical ? (root.hostHeight - target.height) / 2 + target.offsetAlong : (root.hostWidth - target.width) / 2 + target.offsetAlong;
    }

    function slotCross(target) {
        if (!root.controller.farEdge)
            return target.offsetCross;
        return root.controller.isVertical ? root.hostWidth - target.offsetCross - target.width : root.hostHeight - target.offsetCross - target.height;
    }

    // Pinned to the compact target's own screen slot so the face holds still while the island morphs.
    component CompactFace: Loader {
        required property string activity
        required property Component face
        // A free face only centres in the island, so it skips the anchor-resolved slot every drag event would rebuild.
        readonly property var target: root.freeMode ? root.controller.compactTargetFor(activity) : root.resolveTarget(root.controller.compactTargetFor(activity))
        readonly property bool isVertical: root.controller.isVertical
        readonly property real slotsLength: root.controller.usesDotFace(activity) ? 0 : root.controller.stableSlotsLength
        readonly property real leadingLength: root.controller.usesDotFace(activity) ? 0 : root.controller.stableLeadingLength
        readonly property real alongPos: !active || root.freeMode ? 0 : root.snap(root.slotAlong(target) + leadingLength) - root.snap(isVertical ? root.islandY : root.islandX)
        readonly property real crossPos: !active || root.freeMode ? 0 : root.snap(root.slotCross(target)) - root.snap(isVertical ? root.islandX : root.islandY)

        x: root.freeMode ? root.snap((parent.width - (isVertical ? width : target.width)) / 2 + (isVertical ? 0 : leadingLength)) : (isVertical ? crossPos : alongPos)
        y: root.freeMode ? root.snap((parent.height - (isVertical ? target.height : height)) / 2 + (isVertical ? leadingLength : 0)) : (isVertical ? alongPos : crossPos)
        width: isVertical ? target.width : Math.max(root.controller.compactFaceThickness, target.width - slotsLength)
        height: isVertical ? Math.max(root.controller.compactFaceThickness, target.height - slotsLength) : target.height
        asynchronous: false
        sourceComponent: root.compactFaceOverride && root.controller.usesDotFace(activity) ? root.compactFaceOverride : face
        opacity: !active ? 0 : root.controller.isSystemActivity(activity) ? root.systemOpacity(root.compactOpacity) : root.compactOpacity(activity)
        visible: opacity > 0.001
        enabled: opacity >= 0.5
    }

    // Pinned to the sheet's settled slot so the content holds still while the island morphs.
    component ExpandedFace: Loader {
        required property string activity
        readonly property var target: root.controller.expandedTargetFor(activity)
        // A hidden face stays put, so a kept-alive sheet is not re-laid out on every move of the pill.
        readonly property bool placed: active && visible
        readonly property var slot: placed ? root.resolveTarget(target) : target
        readonly property bool isVertical: root.controller.isVertical
        readonly property real inset: root.controller.farEdge ? 0 : root.expandedInset
        readonly property real alongPos: !placed ? 0 : root.snap(root.slotAlong(slot)) - root.snap(isVertical ? root.islandY : root.islandX)
        readonly property real crossPos: !placed ? 0 : root.snap(root.slotCross(slot) + inset) - root.snap(isVertical ? root.islandX : root.islandY)

        x: isVertical ? crossPos : alongPos
        y: isVertical ? alongPos : crossPos
        width: target.width
        height: target.height
        opacity: !active ? 0 : root.controller.isSystemActivity(activity) ? root.systemOpacity(root.expandedOpacity) : root.expandedOpacity(activity)
        visible: opacity > 0.001
        enabled: opacity >= 0.5
        onEnabledChanged: {
            if (enabled && activity === root.activityId)
                root.requestActivityFocus();
        }
        onItemChanged: {
            if (item && activity === root.activityId)
                root.requestActivityFocus();
        }
        onLoaded: root.controller.markVisualsReady(activity)
    }

    CompactFace {
        active: root.surfaceActive("live")
        activity: "live"
        face: root.liveCompactComponent
    }

    ExpandedFace {
        id: liveExpandedLoader

        activity: "live"
        active: root.surfaceActive("live") && (root.expanded || root.expandedFade > 0)
        sourceComponent: root.liveExpandedComponent
    }

    CompactFace {
        active: true
        activity: "home"
        face: root.homeCompactComponent
    }

    ExpandedFace {
        id: homeExpandedLoader

        activity: "home"
        active: root.homeExpandedTouched
        asynchronous: true
        sourceComponent: root.homeExpandedComponent
    }

    CompactFace {
        active: root.mediaSurfaceActive
        activity: "media"
        face: root.mediaCompactComponent
    }

    ExpandedFace {
        id: mediaExpandedLoader

        activity: "media"
        active: root.mediaSurfaceActive && (root.mediaExpandedTouched || root.expanded || (root.expandedFade > 0 && (root.outgoingActivity === "media" || root.outgoingActivity === "")))
        asynchronous: !(root.expanded || root.expandedFade > 0)
        sourceComponent: root.mediaExpandedComponent
    }

    CompactFace {
        active: root.compactFaceActive("launcher")
        activity: "launcher"
        face: root.launcherCompactComponent
    }

    ExpandedFace {
        id: launcherExpandedLoader

        activity: "launcher"
        active: root.expandedFaceActive("launcher")
        asynchronous: true
        sourceComponent: root.launcherExpandedComponent
    }

    CompactFace {
        active: root.compactFaceActive("controlcenter")
        activity: "controlcenter"
        face: root.controlCenterCompactComponent
    }

    ExpandedFace {
        id: controlCenterExpandedLoader
        activity: "controlcenter"
        active: root.expandedFaceActive("controlcenter")
        asynchronous: true
        sourceComponent: root.controlCenterExpandedComponent
    }

    CompactFace {
        active: root.compactFaceActive("wallpaper")
        activity: "wallpaper"
        face: root.wallpaperCompactComponent
    }

    ExpandedFace {
        id: wallpaperExpandedLoader

        activity: "wallpaper"
        active: root.expandedFaceActive("wallpaper")
        asynchronous: true
        sourceComponent: root.wallpaperExpandedComponent
    }

    CompactFace {
        active: root.compactFaceActive("weather")
        activity: "weather"
        face: root.weatherCompactComponent
    }

    ExpandedFace {
        id: weatherExpandedLoader

        activity: "weather"
        active: root.expandedFaceActive("weather")
        asynchronous: true
        sourceComponent: root.weatherExpandedComponent
    }

    CompactFace {
        active: root.compactFaceActive("wellbeing")
        activity: "wellbeing"
        face: root.wellbeingCompactComponent
    }

    ExpandedFace {
        id: wellbeingExpandedLoader

        activity: "wellbeing"
        active: root.expandedFaceActive("wellbeing")
        asynchronous: true
        sourceComponent: root.wellbeingExpandedComponent
    }

    CompactFace {
        active: root.compactFaceActive("notificationcenter")
        activity: "notificationcenter"
        face: root.notificationCenterCompactComponent
    }

    ExpandedFace {
        id: notificationCenterExpandedLoader

        activity: "notificationcenter"
        active: root.expandedFaceActive("notificationcenter")
        asynchronous: true
        sourceComponent: root.notificationCenterExpandedComponent
    }

    CompactFace {
        active: root.compactFaceActive("clipboard")
        activity: "clipboard"
        face: root.clipboardCompactComponent
    }

    ExpandedFace {
        id: clipboardExpandedLoader

        activity: "clipboard"
        active: root.expandedFaceActive("clipboard")
        asynchronous: true
        sourceComponent: root.clipboardExpandedComponent
    }

    CompactFace {
        active: root.compactFaceActive("powermenu")
        activity: "powermenu"
        face: root.powerMenuCompactComponent
    }

    ExpandedFace {
        id: powerMenuExpandedLoader

        activity: "powermenu"
        active: root.expandedFaceActive("powermenu")
        asynchronous: true
        sourceComponent: root.powerMenuExpandedComponent
    }

    CompactFace {
        active: root.compactFaceActive("profiles")
        activity: "profiles"
        face: root.profilesCompactComponent
    }

    ExpandedFace {
        id: profilesExpandedLoader

        activity: "profiles"
        active: root.expandedFaceActive("profiles")
        asynchronous: true
        sourceComponent: root.profilesExpandedComponent
    }

    CompactFace {
        active: root.systemSurfaceActive
        // Media playback sizes to its track; every other kind shares the fixed level pill.
        activity: (root.controller.isSystemActivity(root.renderedActivity) ? root.renderedActivity : root.outgoingActivity) === "mediaplayback" ? "mediaplayback" : "volume"
        face: root.systemCompactComponent
    }

    ExpandedFace {
        activity: "volume"
        active: root.systemSurfaceActive && (root.expanded || root.expandedFade > 0)
        asynchronous: false
        sourceComponent: root.systemExpandedComponent
    }

    CompactFace {
        active: root.surfaceActive("notification")
        activity: "notification"
        face: root.notificationCompactComponent
    }

    ExpandedFace {
        activity: "notification"
        active: root.surfaceActive("notification") && (root.expanded || root.expandedFade > 0)
        asynchronous: false
        sourceComponent: root.notificationExpandedComponent
    }
}
