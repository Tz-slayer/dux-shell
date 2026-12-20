pragma ComponentBehavior: Bound

import QtQuick
import qs.Common
import "../../Common/BluetoothDeviceCatalog.js" as Catalog

Item {
    id: root

    property string deviceName: ""
    property string deviceForm: ""
    property bool live: true
    property bool paused: false
    property string fallbackModelKey: ""

    readonly property string resolvedForm: Catalog.resolveForm(deviceName, deviceForm)
    readonly property bool isInEar: resolvedForm === Catalog.FORM_IN_EAR
    readonly property bool isOverEar: resolvedForm === Catalog.FORM_OVER_EAR
    readonly property bool animationsEnabled: !Theme.reduceMotion

    property real budDeploy: animationsEnabled ? 0.0 : 1.0
    property real caseShift: animationsEnabled ? 0.0 : 1.0
    property bool entered: !animationsEnabled

    readonly property real artBottomPad: Theme.spacingXS
    readonly property real emergeSpread: Theme.spacingL
    readonly property real emergeScale: 0.48
    readonly property real emergeDrop: Theme.spacingL

    function modelKeyFor(form) {
        if (root.fallbackModelKey.length > 0 && Catalog.modelBelongsToForm(root.fallbackModelKey, form))
            return root.fallbackModelKey;
        return Catalog.resolveModelKey(root.deviceName, form);
    }

    function slotSource(slot) {
        const form = root.resolvedForm;
        if (Catalog.assetSlots(form).indexOf(slot) === -1)
            return "";
        return Qt.resolvedUrl(`../../assets/devices/earphone/${root.modelKeyFor(form)}/${slot}.webp`);
    }

    function noteAssetMissing() {
        const generic = Catalog.FORM_GENERIC_MODEL[root.resolvedForm];
        if (generic && generic !== root.modelKeyFor(root.resolvedForm))
            root.fallbackModelKey = generic;
    }

    function lerp(a, b, t) {
        return a + (b - a) * t;
    }

    function playEntrance() {
        choreo.stop();
        if (!animationsEnabled) {
            budDeploy = 1.0;
            caseShift = 1.0;
            entered = true;
            return;
        }
        budDeploy = 0.0;
        caseShift = 0.0;
        entered = true;
        choreo.restart();
    }

    onDeviceFormChanged: fallbackModelKey = ""
    onDeviceNameChanged: fallbackModelKey = ""
    onLiveChanged: {
        if (live)
            playEntrance();
        else
            choreo.stop();
    }

    Component.onCompleted: {
        if (live)
            playEntrance();
    }

    implicitWidth: 320
    implicitHeight: 96

    ParallelAnimation {
        id: choreo

        SequentialAnimation {
            PauseAnimation {
                duration: Math.round(Theme.expressiveDurations.expressiveFastEffects * 0.6)
            }
            NumberAnimation {
                target: root
                property: "budDeploy"
                from: 0.0
                to: 1.0
                duration: Theme.expressiveDurations.expressiveDefaultSpatial
                easing.type: Easing.BezierSpline
                easing.bezierCurve: Theme.expressiveCurves.expressiveDefaultSpatial
            }
        }

        SequentialAnimation {
            PauseAnimation {
                duration: Math.round(Theme.expressiveDurations.expressiveFastEffects * 0.8)
            }
            NumberAnimation {
                target: root
                property: "caseShift"
                from: 0.0
                to: 1.0
                duration: Theme.expressiveDurations.expressiveDefaultSpatial
                easing.type: Easing.BezierSpline
                easing.bezierCurve: Theme.expressiveCurves.expressiveDefaultSpatial
            }
        }
    }

    Item {
        id: floatStage

        anchors.fill: parent

        SequentialAnimation on y {
            running: root.animationsEnabled && root.live && !root.paused && !choreo.running
            loops: Animation.Infinite
            onRunningChanged: {
                if (!running)
                    floatStage.y = 0;
            }

            NumberAnimation {
                to: -2
                duration: 2400
                easing.type: Easing.InOutSine
            }
            NumberAnimation {
                to: 2
                duration: 2400
                easing.type: Easing.InOutSine
            }
        }

        Item {
            id: twsStage

            anchors.fill: parent
            visible: root.isInEar

            readonly property real colSpacing: Theme.spacingM
            readonly property real colWidth: (width - colSpacing * 2) / 3
            readonly property real col0X: 0
            readonly property real col1X: colWidth + colSpacing
            readonly property real col2X: (colWidth + colSpacing) * 2

            Item {
                id: caseItem
                z: 2
                x: root.lerp(twsStage.col1X, twsStage.col2X, root.caseShift)
                y: 0
                width: twsStage.colWidth
                height: parent.height

                Image {
                    anchors.horizontalCenter: parent.horizontalCenter
                    anchors.bottom: parent.bottom
                    anchors.bottomMargin: root.artBottomPad
                    width: 96
                    height: 77
                    source: root.slotSource("case")
                    sourceSize: Qt.size(380, 240)
                    fillMode: Image.PreserveAspectFit
                    smooth: true
                    mipmap: true
                    onStatusChanged: if (status === Image.Error) root.noteAssetMissing()
                }
            }

            Item {
                id: rightBudItem
                z: 1
                width: twsStage.colWidth
                height: parent.height
                x: root.lerp(twsStage.col1X + root.emergeSpread, twsStage.col1X, root.budDeploy)
                y: root.lerp(root.emergeDrop, 0, root.budDeploy)
                scale: root.lerp(root.emergeScale, 1, root.budDeploy)

                Image {
                    anchors.horizontalCenter: parent.horizontalCenter
                    anchors.bottom: parent.bottom
                    anchors.bottomMargin: root.artBottomPad
                    width: 66
                    height: 77
                    source: root.slotSource("earbud_r")
                    sourceSize: Qt.size(300, 265)
                    fillMode: Image.PreserveAspectFit
                    smooth: true
                    mipmap: true
                    onStatusChanged: if (status === Image.Error) root.noteAssetMissing()
                }
            }

            Item {
                id: leftBudItem
                z: 1
                width: twsStage.colWidth
                height: parent.height
                x: root.lerp(twsStage.col1X - root.emergeSpread, twsStage.col0X, root.budDeploy)
                y: root.lerp(root.emergeDrop, 0, root.budDeploy)
                scale: root.lerp(root.emergeScale, 1, root.budDeploy)

                Image {
                    anchors.horizontalCenter: parent.horizontalCenter
                    anchors.bottom: parent.bottom
                    anchors.bottomMargin: root.artBottomPad
                    width: 66
                    height: 77
                    source: root.slotSource("earbud_l")
                    sourceSize: Qt.size(300, 265)
                    fillMode: Image.PreserveAspectFit
                    smooth: true
                    mipmap: true
                    onStatusChanged: if (status === Image.Error) root.noteAssetMissing()
                }
            }
        }

        Item {
            id: overEarStage

            anchors.fill: parent
            visible: root.isOverEar

            Image {
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.bottom: parent.bottom
                anchors.bottomMargin: root.artBottomPad
                width: 190
                height: 88
                source: root.slotSource("steady")
                sourceSize: Qt.size(400, 400)
                fillMode: Image.PreserveAspectFit
                smooth: true
                mipmap: true
                scale: root.entered ? 1 : 0.9
                opacity: root.entered ? 1 : 0
                onStatusChanged: if (status === Image.Error) root.noteAssetMissing()

                Behavior on scale {
                    enabled: root.animationsEnabled
                    NumberAnimation {
                        duration: Theme.expressiveDurations.expressiveDefaultSpatial
                        easing.type: Easing.BezierSpline
                        easing.bezierCurve: Theme.expressiveCurves.expressiveDefaultSpatial
                    }
                }

                Behavior on opacity {
                    enabled: root.animationsEnabled
                    NumberAnimation {
                        duration: Theme.expressiveDurations.expressiveEffects
                        easing.type: Easing.BezierSpline
                        easing.bezierCurve: Theme.expressiveCurves.expressiveEffects
                    }
                }
            }
        }

        MouseArea {
            anchors.fill: parent
            cursorShape: Qt.PointingHandCursor
            onClicked: root.playEntrance()
        }
    }
}
