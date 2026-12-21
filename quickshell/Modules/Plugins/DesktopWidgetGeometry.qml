import QtQuick
import qs.Common
import qs.Services

QtObject {
    id: root
    property string instanceId: ""
    property var instanceData: null
    property var screen: null
    property real minWidth: 100
    property real minHeight: 100
    property bool forceSquare: false
    property real aspectRatio: 0
    property bool lockScreen: false

    readonly property bool componentLocksAspectRatio: aspectRatio > 0 || forceSquare
    readonly property bool userLockAspectRatio: !componentLocksAspectRatio && (instanceData?.config?.lockAspectRatio ?? false)
    readonly property real userAspectRatio: Number(instanceData?.config?.lockedAspectRatio ?? 0)
    readonly property real fallbackLockedAspectRatio: (rawStoredWidth > 0 && rawStoredHeight > 0) ? (rawStoredWidth / rawStoredHeight) : (defaultWidth / Math.max(1, defaultHeight))
    readonly property real effectiveAspectRatio: aspectRatio > 0
        ? aspectRatio
        : (forceSquare ? 1 : (userLockAspectRatio ? (userAspectRatio > 0 ? userAspectRatio : fallbackLockedAspectRatio) : 0))
    readonly property real clampedMinWidth: effectiveAspectRatio > 0 ? Math.max(minWidth, minHeight * effectiveAspectRatio) : minWidth
    readonly property real clampedMaxWidth: effectiveAspectRatio > 0 ? Math.max(clampedMinWidth, Math.min(screenWidth, screenHeight * effectiveAspectRatio)) : screenWidth

    readonly property bool isInstance: instanceId !== "" && instanceData !== null
    readonly property bool syncPositionAcrossScreens: instanceData?.config?.syncPositionAcrossScreens ?? false
    readonly property string screenKey: SettingsData.getScreenDisplayName(screen)
    readonly property string positionKey: syncPositionAcrossScreens ? "_synced" : screenKey
    readonly property var storedPositions: SessionData.desktopWidgetInstancePositions[instanceId] ?? null
    readonly property var anchorKeys: ({
            x: "anchorX",
            y: "anchorY"
        })

    readonly property int screenWidth: screen?.width ?? 1920
    readonly property int screenHeight: screen?.height ?? 1080

    function storedGeometry(key) {
        if (!isInstance)
            return undefined;
        return storedPositions?.[positionKey]?.[key];
    }

    function anchoredPosition(anchor, offset, extent, size) {
        switch (anchor) {
        case "center":
            return (extent - size) / 2 + offset;
        case "end":
            return extent - size - offset;
        }
        return offset;
    }

    function storedCoordinate(key, extent, size, fallback) {
        const offset = storedGeometry(key);
        if (offset === undefined)
            return fallback;
        return anchoredPosition(storedGeometry(anchorKeys[key]), syncPositionAcrossScreens ? offset * extent : offset, extent, size);
    }

    property bool ignoreSavedPosition: false
    readonly property bool hasSavedPosition: !ignoreSavedPosition && storedGeometry("x") !== undefined
    readonly property bool hasSavedSize: storedGeometry("width") !== undefined

    property real defaultWidth: 280
    property real defaultHeight: 180
    property real defaultX: screenWidth / 2 - savedWidth / 2
    property real defaultY: screenHeight / 2 - savedHeight / 2

    readonly property real savedX: ignoreSavedPosition ? defaultX : storedCoordinate("x", screenWidth, widgetWidth, defaultX)
    readonly property real savedY: ignoreSavedPosition ? defaultY : storedCoordinate("y", screenHeight, widgetHeight, defaultY)
    readonly property var rawStoredWidth: storedGeometry("width")
    readonly property var rawStoredHeight: storedGeometry("height")
    readonly property real savedWidth: {
        if (rawStoredWidth === undefined)
            return defaultWidth;
        if (effectiveAspectRatio > 0 && rawStoredHeight !== undefined && rawStoredHeight > 0)
            return Math.sqrt(rawStoredWidth * rawStoredHeight * effectiveAspectRatio);
        return rawStoredWidth;
    }
    readonly property real savedHeight: effectiveAspectRatio > 0 ? savedWidth / effectiveAspectRatio : (rawStoredHeight ?? defaultHeight)

    property real dragOverrideX: -1
    property real dragOverrideY: -1
    property real dragOverrideW: -1
    property real dragOverrideH: -1
    property bool squareSnapped: false

    readonly property var externalOverride: (!lockScreen && instanceId !== "") ? (DesktopWidgetRegistry.liveGeometryOverrides[instanceId] ?? null) : null
    readonly property real effectiveX: dragOverrideX >= 0 ? dragOverrideX : ((externalOverride?.x ?? -1) >= 0 ? externalOverride.x : savedX)
    readonly property real effectiveY: dragOverrideY >= 0 ? dragOverrideY : ((externalOverride?.y ?? -1) >= 0 ? externalOverride.y : savedY)
    readonly property real effectiveW: dragOverrideW >= 0 ? dragOverrideW : ((externalOverride?.w ?? -1) >= 0 ? externalOverride.w : savedWidth)
    readonly property real effectiveH: dragOverrideH >= 0 ? dragOverrideH : ((externalOverride?.h ?? -1) >= 0 ? externalOverride.h : savedHeight)

    readonly property real widgetX: Math.max(0, Math.min(effectiveX, screenWidth - widgetWidth))
    readonly property real widgetY: Math.max(0, Math.min(effectiveY, screenHeight - widgetHeight))
    readonly property real widgetWidth: effectiveAspectRatio > 0
        ? Math.max(clampedMinWidth, Math.min(effectiveW, clampedMaxWidth))
        : Math.max(minWidth, Math.min(effectiveW, screenWidth))
    readonly property real widgetHeight: effectiveAspectRatio > 0
        ? widgetWidth / effectiveAspectRatio
        : Math.max(minHeight, Math.min(effectiveH, screenHeight))

    property var _gridSettingsTrigger: lockScreen ? SessionData.lockScreenWidgetGridSettings : SessionData.desktopWidgetGridSettings
    readonly property int gridSize: {
        void _gridSettingsTrigger;
        return SessionData.getWidgetGridSetting(lockScreen, screenKey, "size", 40);
    }
    readonly property bool gridEnabled: {
        void _gridSettingsTrigger;
        return SessionData.getWidgetGridSetting(lockScreen, screenKey, "enabled", false);
    }

    function snapToGrid(value) {
        return Math.round(value / gridSize) * gridSize;
    }

    function clearDragOverrides() {
        dragOverrideX = -1;
        dragOverrideY = -1;
        dragOverrideW = -1;
        dragOverrideH = -1;
        squareSnapped = false;
    }

    function requestResize(width, height) {
        if (width < minWidth || height < minHeight)
            return;
        if (width > screenWidth || height > screenHeight)
            return;
        dragOverrideW = width;
        dragOverrideH = height;
    }

    function clearResize() {
        dragOverrideW = -1;
        dragOverrideH = -1;
    }

    function saveGeometry(updates) {
        if (!isInstance)
            return;
        SessionData.updateDesktopWidgetInstancePosition(instanceId, positionKey, updates);
    }

    // Nearest of start edge, center and end edge wins, so a widget dropped near the right grows leftward.
    function anchorFor(position, extent, size) {
        const toStart = position;
        const toCenter = Math.abs(position - (extent - size) / 2);
        const toEnd = extent - size - position;
        if (toCenter <= toStart && toCenter <= toEnd)
            return "center";
        return toEnd < toStart ? "end" : "start";
    }

    function anchoredOffset(anchor, position, extent, size) {
        switch (anchor) {
        case "center":
            return position - (extent - size) / 2;
        case "end":
            return extent - size - position;
        }
        return position;
    }

    function savePosition(finalX, finalY) {
        const anchorX = anchorFor(finalX, screenWidth, widgetWidth);
        const anchorY = anchorFor(finalY, screenHeight, widgetHeight);
        const offsetX = anchoredOffset(anchorX, finalX, screenWidth, widgetWidth);
        const offsetY = anchoredOffset(anchorY, finalY, screenHeight, widgetHeight);
        saveGeometry({
            x: syncPositionAcrossScreens ? offsetX / screenWidth : offsetX,
            y: syncPositionAcrossScreens ? offsetY / screenHeight : offsetY,
            anchorX: anchorX === "start" ? undefined : anchorX,
            anchorY: anchorY === "start" ? undefined : anchorY
        });
    }

    function saveSize(finalW, finalH) {
        if (effectiveAspectRatio > 0) {
            const w = Math.max(clampedMinWidth, Math.min(finalW, clampedMaxWidth));
            saveGeometry({
                width: w,
                height: w / effectiveAspectRatio
            });
            return;
        }
        saveGeometry({
            width: finalW,
            height: finalH
        });
    }

    function saveDefaultGeometry(defaultWidth, defaultHeight) {
        if (!hasSavedSize) {
            const finalW = Math.max(minWidth, Math.min(defaultWidth, screenWidth));
            const finalH = Math.max(minHeight, Math.min(defaultHeight, screenHeight));
            saveSize(finalW, finalH);
        }
        if (hasSavedPosition)
            return;
        const finalX = Math.max(0, Math.min(screenWidth / 2 - widgetWidth / 2, screenWidth - widgetWidth));
        const finalY = Math.max(0, Math.min(screenHeight / 2 - widgetHeight / 2, screenHeight - widgetHeight));
        savePosition(finalX, finalY);
    }

    function dragMoveTo(startX, startY, dx, dy) {
        let newX = Math.max(0, Math.min(startX + dx, screenWidth - widgetWidth));
        let newY = Math.max(0, Math.min(startY + dy, screenHeight - widgetHeight));
        if (!gridEnabled)
            return Qt.point(newX, newY);
        newX = Math.max(0, Math.min(snapToGrid(newX), screenWidth - widgetWidth));
        newY = Math.max(0, Math.min(snapToGrid(newY), screenHeight - widgetHeight));
        return Qt.point(newX, newY);
    }

    function dragResizeTo(startWidth, startHeight, dx, dy, squareResize = false) {
        const maxWidth = screenWidth - widgetX;
        const maxHeight = screenHeight - widgetY;
        if (effectiveAspectRatio > 0) {
            const r = effectiveAspectRatio;
            const boundMaxW = Math.min(maxWidth, maxHeight * r);
            const boundMinW = Math.min(boundMaxW, clampedMinWidth);
            const boundMaxH = boundMaxW / r;
            const boundMinH = boundMinW / r;
            squareSnapped = false;
            const byWidth = Math.abs(dx / Math.max(1, startWidth)) >= Math.abs(dy / Math.max(1, startHeight));
            if (byWidth) {
                let w = Math.max(boundMinW, Math.min(startWidth + dx, boundMaxW));
                if (gridEnabled)
                    w = Math.max(boundMinW, Math.min(snapToGrid(w), boundMaxW));
                return Qt.size(w, w / r);
            }
            let h = Math.max(boundMinH, Math.min(startHeight + dy, boundMaxH));
            if (gridEnabled)
                h = Math.max(boundMinH, Math.min(snapToGrid(h), boundMaxH));
            return Qt.size(h * r, h);
        }

        let newW = Math.max(minWidth, Math.min(startWidth + dx, maxWidth));
        let newH = Math.max(minHeight, Math.min(startHeight + dy, maxHeight));
        if (gridEnabled) {
            newW = Math.max(minWidth, snapToGrid(newW));
            newH = Math.max(minHeight, snapToGrid(newH));
        }
        if (squareResize) {
            squareSnapped = true;
            const minSize = Math.max(minWidth, minHeight);
            const maxSquare = Math.min(maxWidth, maxHeight);
            let size = Math.min(Math.max(newW, newH), maxSquare);
            if (gridEnabled && size < Math.max(newW, newH))
                size = Math.floor(size / gridSize) * gridSize;
            size = Math.max(minSize, size);
            return Qt.size(size, size);
        }
        squareSnapped = Math.abs(newW - newH) <= (gridEnabled ? gridSize / 2 : Theme.spacingL);
        if (!squareSnapped)
            return Qt.size(newW, newH);
        const size = Math.max(newW, newH);
        return Qt.size(Math.min(size, screenWidth - widgetX), Math.min(size, screenHeight - widgetY));
    }
}
