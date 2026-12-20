pragma Singleton
pragma ComponentBehavior: Bound

import QtCore
import QtQuick
import Quickshell
import Quickshell.Io
import qs.Common
import "AudioAnalysis.js" as AudioAnalysis

// Single shared cava capture service for both built-in shell visualizers and plugins.
Singleton {
    id: root

    property bool cavaAvailable: false
    property bool _cavaChecked: false
    property bool _probeWanted: false

    property var _consumers: ({})
    property var _demand: AudioAnalysis.aggregateDemands(null)
    property string _desiredKey: ""
    property string _runningKey: ""
    property string _runningConfig: ""
    property int _runningBands: 6
    property int _runningFps: 25
    property int _runningSensitivity: 30
    property int _runningLevelsSensitivity: 100
    property bool _runningLegacyOnly: true
    property bool _rebuilding: false

    property var rawBands: []
    property int captureSensitivity: 30
    property bool silent: true
    property var bands16: AudioAnalysis.zeroArray(16)
    property real level: 0
    property list<int> legacy6Values: [0, 0, 0, 0, 0, 0]

    readonly property bool running: cavaProcess.running
    readonly property bool active: _demand.active
    readonly property int activeBands: _runningBands
    readonly property int activeFps: _runningFps

    signal beat(real strength)
    signal frame

    property var _levelState: AudioAnalysis.createLevelState()
    readonly property string _confPath: `${Paths.strip(StandardPaths.writableLocation(StandardPaths.TempLocation))}/dms-audio-analysis-${Date.now()}-${Math.floor(Math.random() * 1000000)}.conf`

    function ensureProbed() {
        if (!_probeWanted)
            _probeWanted = true;
        _checkCava();
    }

    function setProbeWanted(wanted) {
        if (wanted) {
            ensureProbed();
            return;
        }
        _probeWanted = false;
    }

    function setConsumer(id, config) {
        if (!id)
            return;
        ensureProbed();
        const next = Object.assign({}, _consumers);
        next[id] = config;
        _consumers = next;
        _syncDemand();
    }

    function removeConsumer(id) {
        if (!id || !(id in _consumers))
            return;
        const next = Object.assign({}, _consumers);
        delete next[id];
        _consumers = next;
        _syncDemand();
    }

    function spectrumFor(count, requestedSensitivity = 100, prev = null, noiseReduction = 80) {
        const targetCount = AudioAnalysis.clampBands(count, 16);
        if (!_demand.active || rawBands.length === 0)
            return { bands: AudioAnalysis.zeroArray(targetCount), silent: true };
        const sens = AudioAnalysis.clampSensitivity(requestedSensitivity, 100);
        const gain = sens / Math.max(1, captureSensitivity);
        const resampled = AudioAnalysis.resampleBands(rawBands, targetCount, gain);
        return AudioAnalysis.smoothBands(prev, resampled, AudioAnalysis.smoothingAlpha(noiseReduction));
    }

    function _syncDemand() {
        const next = AudioAnalysis.aggregateDemands(_consumers);
        _demand = next;

        if (!next.active) {
            _desiredKey = "";
            _resetOutputs();
            if (cavaProcess.running)
                lingerTimer.restart();
            return;
        }

        lingerTimer.stop();
        const nextKey = `${next.bands}:${next.fps}:${next.sensitivity}:${next.legacyOnly ? 1 : 0}`;
        _desiredKey = nextKey;

        if (!next.needLevels)
            _resetLevels();

        if (!cavaProcess.running && !_rebuilding) {
            _applyDesiredConfig(next, nextKey);
            return;
        }

        if (nextKey === _runningKey) {
            _runningLevelsSensitivity = next.levelsSensitivity;
            return;
        }

        _applyDesiredConfig(next, nextKey);
        _rebuilding = true;
        rebuildTimer.restart();
    }

    function _applyDesiredConfig(demand, key) {
        _runningKey = key;
        _runningBands = demand.bands;
        _runningFps = demand.fps;
        _runningSensitivity = demand.sensitivity;
        _runningLevelsSensitivity = demand.levelsSensitivity;
        _runningLegacyOnly = demand.legacyOnly;
        _runningConfig = AudioAnalysis.buildCavaConfig(demand);
    }

    function _resetLevels() {
        AudioAnalysis.resetLevelState(_levelState);
        bands16 = AudioAnalysis.zeroArray(16);
        level = 0;
    }

    function _resetOutputs() {
        rawBands = [];
        silent = true;
        legacy6Values = [0, 0, 0, 0, 0, 0];
        _resetLevels();
    }

    function _checkCava() {
        if (!(_probeWanted || _demand.active) || _cavaChecked || cavaCheck.running)
            return;
        cavaCheck.running = true;
    }

    Process {
        id: cavaCheck
        command: ["sh", "-c", "command -v cava"]
        running: false
        onExited: exitCode => {
            root._cavaChecked = true;
            root.cavaAvailable = exitCode === 0 && Quickshell.env("DMS_DISABLE_CAVA") !== "1";
        }
    }

    Timer {
        id: lingerTimer
        interval: Timing.timeoutLong
    }

    Timer {
        id: rebuildTimer
        interval: 150
        repeat: false
        onTriggered: root._rebuilding = false
    }

    Process {
        id: cavaProcess

        // Keep stream open across short morphs/gaps to avoid PipeWire quantum glitches (#810).
        running: root.cavaAvailable && (root._demand.active || lingerTimer.running) && !root._rebuilding && root._runningConfig !== ""
        environment: ({
                "PIPEWIRE_LATENCY": "2400/48000",
                "PULSE_LATENCY_MSEC": "50"
            })
        command: ["sh", "-c", `cat <<'CAVACONF' > ${root._confPath}
${root._runningConfig}
CAVACONF
exec cava -p ${root._confPath} < /dev/null`]

        onRunningChanged: {
            if (!running)
                root._resetOutputs();
        }

        stdout: SplitParser {
            splitMarker: "\n"
            onRead: data => {
                if (!root._demand.active || !data || data.length === 0)
                    return;

                const parsed = AudioAnalysis.parseAsciiFrame(data, root._runningBands);
                if (!parsed)
                    return;

                root.rawBands = parsed;
                root.captureSensitivity = root._runningSensitivity;

                let quiet = true;
                for (let i = 0; i < parsed.length; i++) {
                    if (parsed[i] > 0.01) {
                        quiet = false;
                        break;
                    }
                }
                root.silent = quiet;

                if (root._demand.needLegacy6) {
                    const next6 = AudioAnalysis.stepLegacy6(root.legacy6Values, parsed, root._runningSensitivity, root._runningLegacyOnly);
                    if (!AudioAnalysis.arraysEqual(next6, root.legacy6Values))
                        root.legacy6Values = next6;
                }

                if (root._demand.needLevels) {
                    const levelGain = root._runningLevelsSensitivity / Math.max(1, root._runningSensitivity);
                    const raw16 = AudioAnalysis.resampleBands(parsed, 16, levelGain);
                    const analyzed = AudioAnalysis.stepLevels(root._levelState, raw16, root._runningFps);
                    root.bands16 = analyzed.bands;
                    root.level = analyzed.level;
                    if (analyzed.beatStrength > 0)
                        root.beat(analyzed.beatStrength);
                }

                root.frame();
            }
        }
    }
}
