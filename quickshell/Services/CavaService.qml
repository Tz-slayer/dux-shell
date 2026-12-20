pragma Singleton
pragma ComponentBehavior: Bound

import QtQuick
import Quickshell
import qs.Common

Singleton {
    id: root
    property list<int> values: Array(6)
    property int refCount: 0
    readonly property bool cavaAvailable: AudioAnalysisService.cavaAvailable
    readonly property bool cavaWanted: SettingsData.audioVisualizerEnabled || refCount > 0

    onCavaWantedChanged: AudioAnalysisService.setProbeWanted(root.cavaWanted)
    onRefCountChanged: {
        if (root.refCount <= 0)
            root.values = Array(6).fill(0);
    }

    Component.onCompleted: AudioAnalysisService.setProbeWanted(root.cavaWanted)

    readonly property AudioAnalysisSubscription _subscription: AudioAnalysisSubscription {
        active: root.cavaWanted && root.refCount > 0
        probeWhenInactive: false
        bands: 6
        fps: 25
        sensitivity: 30
        legacy6: true
    }

    readonly property Connections _analysisConn: Connections {
        target: AudioAnalysisService
        enabled: root.cavaAvailable && root.refCount > 0
        function onLegacy6ValuesChanged() {
            root.values = AudioAnalysisService.legacy6Values;
        }
    }
}
