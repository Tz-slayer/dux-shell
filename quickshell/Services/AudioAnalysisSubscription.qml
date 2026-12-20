pragma ComponentBehavior: Bound

import QtQuick
import "AudioAnalysis.js" as AudioAnalysis

// Declarative subscription handle for AudioAnalysisService. Automatically removes
// the consumer on deactivation or destruction so background capture never leaks.
QtObject {
    id: root

    property bool active: false
    property bool probeWhenInactive: true
    property int bands: 16
    property int fps: 30
    property int sensitivity: 100
    property int noiseReduction: 80
    property bool needLevels: false
    property bool legacy6: false

    readonly property bool available: AudioAnalysisService.cavaAvailable
    readonly property bool running: active && AudioAnalysisService.running
    readonly property int effectiveBands: AudioAnalysis.clampBands(bands, legacy6 ? 6 : 16)
    readonly property int effectiveFps: AudioAnalysis.clampFps(fps, legacy6 ? 25 : 30)
    readonly property int effectiveSensitivity: AudioAnalysis.clampSensitivity(sensitivity, legacy6 ? 30 : 100)

    property var spectrum: AudioAnalysis.zeroArray(effectiveBands)
    property bool silent: true
    property var bands16: AudioAnalysis.zeroArray(16)
    property real level: 0

    signal beat(real strength)
    signal frame

    readonly property string _consumerId: "audio-sub-" + Math.random().toString(36).slice(2) + "-" + Date.now()
    property var _smoothState: []

    function _sync() {
        if (!active) {
            AudioAnalysisService.removeConsumer(_consumerId);
            _smoothState = [];
            spectrum = AudioAnalysis.zeroArray(effectiveBands);
            silent = true;
            bands16 = AudioAnalysis.zeroArray(16);
            level = 0;
            return;
        }
        AudioAnalysisService.setConsumer(_consumerId, {
            active: true,
            bands: effectiveBands,
            fps: effectiveFps,
            sensitivity: effectiveSensitivity,
            legacy6,
            needLevels
        });
    }

    onActiveChanged: _sync()
    onEffectiveBandsChanged: {
        _smoothState = [];
        if (active)
            _sync();
        else
            spectrum = AudioAnalysis.zeroArray(effectiveBands);
    }
    onEffectiveFpsChanged: {
        if (active)
            _sync();
    }
    onEffectiveSensitivityChanged: {
        if (active)
            _sync();
    }
    onNeedLevelsChanged: {
        if (active)
            _sync();
    }
    onLegacy6Changed: {
        if (active)
            _sync();
    }

    Component.onCompleted: {
        if (probeWhenInactive || active)
            AudioAnalysisService.ensureProbed();
        if (active)
            _sync();
    }

    Component.onDestruction: AudioAnalysisService.removeConsumer(_consumerId)

    readonly property Connections _serviceConn: Connections {
        target: AudioAnalysisService
        enabled: root.active

        function onFrame() {
            if (root.needLevels) {
                root.bands16 = AudioAnalysisService.bands16;
                root.level = AudioAnalysisService.level;
                if (root.effectiveBands === 16) {
                    root.spectrum = root.bands16;
                    root.silent = AudioAnalysisService.silent;
                    root.frame();
                    return;
                }
            }
            const next = AudioAnalysisService.spectrumFor(root.effectiveBands, root.effectiveSensitivity, root._smoothState, root.noiseReduction);
            root._smoothState = next.bands;
            root.spectrum = next.bands;
            root.silent = next.silent;
            root.frame();
        }

        function onBeat(strength) {
            if (root.needLevels)
                root.beat(strength);
        }
    }
}
