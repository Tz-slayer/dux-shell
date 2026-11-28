pragma ComponentBehavior: Bound

import QtQuick
import qs.Common
import qs.DCommon.Widgets
import "../../../Common/SettingsContext.js" as SettingsContext

Item {
    id: root
    readonly property var _pal: Theme.ofWindow(Window.window)

    property string currentPage: ""
    property bool compact: false
    property real maxTotalWidth: 420

    readonly property string scopeKind: SettingsContext.scopeKindForPage(currentPage)
    readonly property var screens: SettingsUiState.activeScreens
    readonly property bool multiScreen: screens.length > 1
    readonly property bool shown: screens.length > 0

    readonly property var barConfig: {
        void SettingsData.barConfigs;
        void SettingsUiState.selectedBarId;
        return SettingsData.getBarConfig(SettingsUiState.selectedBarId);
    }
    readonly property var barScreens: barConfig ? ShellLayout.assignedScreens(barConfig) : []
    readonly property bool barShared: scopeKind === "bar" && barConfig && barScreens.length > 1
    readonly property bool canSplitBar: barShared && !SettingsData.isIslandBarConfig(barConfig) && SettingsData.edgeBarConfigCount < 4

    readonly property var dockConfig: {
        void SettingsData.dockConfigs;
        void SettingsUiState.dockHubSelection;
        return SettingsData.getDockConfig(SettingsUiState.dockHubSelection);
    }
    readonly property int dockScreenCount: {
        if (!dockConfig)
            return 0;
        const prefs = dockConfig.screenPreferences || ["all"];
        if (prefs.includes("all"))
            return screens.length;
        return screens.filter(screen => SettingsData.isScreenInPreferences(screen, prefs)).length;
    }
    readonly property bool dockShared: scopeKind === "dock" && dockConfig && dockScreenCount > 1

    readonly property bool showWallpaperSplit: scopeKind === "wallpaper" && multiScreen && !SessionData.perMonitorWallpaper
    readonly property bool showSplitButton: !compact && (showWallpaperSplit || canSplitBar || dockShared)
    readonly property int sharedCount: scopeKind === "bar" ? barScreens.length : (scopeKind === "dock" ? dockScreenCount : (scopeKind === "wallpaper" ? screens.length : 0))
    readonly property bool showSharedHint: showSplitButton && sharedCount > 1 && maxTotalWidth >= 320

    readonly property string syncedScreenName: SettingsUiState.activeScreenName
    onSyncedScreenNameChanged: {
        if (screenDropdown.currentValue !== syncedScreenName)
            screenDropdown.currentValue = syncedScreenName;
    }

    implicitWidth: shown ? Math.min(maxTotalWidth, headerRow.implicitWidth) : 0
    implicitHeight: shown ? Theme.buttonHeightXS : 0
    width: implicitWidth
    height: implicitHeight
    visible: shown

    TextMetrics {
        id: displayNameMetrics

        font.family: Theme.fontFamily
        font.pixelSize: Theme.fontSizeSmall
        text: SettingsUiState.activeScreenDisplayName
    }

    Row {
        id: headerRow

        height: Theme.buttonHeightXS
        spacing: Theme.spacingS

        Rectangle {
            id: singleScreenChip

            visible: !root.multiScreen
            height: Theme.buttonHeightXS
            implicitWidth: singleChipContent.implicitWidth + Theme.spacingM * 2
            radius: Theme.cornerRadius
            color: SettingsMetrics.controlSurfaceFor(_pal)
            border.width: Theme.layerOutlineWidth
            border.color: _pal.outlineMedium
            anchors.verticalCenter: parent.verticalCenter

            Row {
                id: singleChipContent

                anchors.centerIn: parent
                spacing: Theme.spacingXS

                DIcon {
                    name: "monitor"
                    size: Theme.iconSizeSmall
                    color: _pal.primary
                    anchors.verticalCenter: parent.verticalCenter
                }

                StyledText {
                    text: SettingsUiState.activeScreenDisplayName
                    font.pixelSize: Theme.fontSizeSmall
                    font.weight: Theme.fontWeightMedium
                    color: _pal.surfaceText
                    anchors.verticalCenter: parent.verticalCenter
                }
            }
        }

        DDropdown {
            id: screenDropdown

            visible: root.multiScreen
            width: Math.min(180, root.maxTotalWidth, Math.max(108, Math.ceil(displayNameMetrics.advanceWidth) + Theme.iconSizeMedium + Theme.iconSize + Theme.spacingL + Theme.spacingS * 4))
            height: Theme.buttonHeightXS
            triggerHeight: Theme.buttonHeightXS
            triggerRadius: Theme.cornerRadius
            downKeyOpens: false
            backgroundColor: SettingsMetrics.controlSurfaceFor(_pal)
            normalBorderColor: _pal.outlineMedium
            options: SettingsUiState.screenDisplayNames()
            optionValues: root.screens.map(screen => screen.name)
            optionIcons: root.screens.map(() => "monitor")
            Accessible.name: I18n.tr("Display")
            anchors.verticalCenter: parent.verticalCenter
            Component.onCompleted: currentValue = root.syncedScreenName
            onValueChanged: screenName => {
                if (screenName && screenName !== SettingsUiState.activeScreenName)
                    SettingsUiState.syncForScreen(screenName);
            }
        }

        StyledText {
            visible: root.showSharedHint
            text: I18n.tr("%1 displays").arg(root.sharedCount)
            font.pixelSize: Theme.fontSizeSmall
            color: _pal.surfaceVariantText
            anchors.verticalCenter: parent.verticalCenter
        }

        DButton {
            visible: !root.compact && root.showWallpaperSplit
            text: I18n.tr("Per display")
            buttonHeight: Theme.buttonHeightXS
            horizontalPadding: Theme.spacingM
            anchors.verticalCenter: parent.verticalCenter
            onClicked: SessionData.setPerMonitorWallpaper(true)
        }

        DButton {
            visible: !root.compact && root.canSplitBar
            text: I18n.tr("Separate")
            buttonHeight: Theme.buttonHeightXS
            horizontalPadding: Theme.spacingM
            anchors.verticalCenter: parent.verticalCenter
            onClicked: SettingsUiState.splitSelectedBarForActiveScreen()
        }

        DButton {
            visible: !root.compact && root.dockShared
            text: I18n.tr("Separate")
            buttonHeight: Theme.buttonHeightXS
            horizontalPadding: Theme.spacingM
            anchors.verticalCenter: parent.verticalCenter
            onClicked: SettingsUiState.splitSelectedDockForActiveScreen()
        }
    }
}
