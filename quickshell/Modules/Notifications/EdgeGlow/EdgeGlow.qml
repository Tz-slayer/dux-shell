pragma ComponentBehavior: Bound

import QtQuick
import Quickshell

// One glow pair per screen, so every display lights its own sides.
Variants {
    model: Quickshell.screens

    delegate: EdgeGlowScreen {
        required property var modelData

        screen: modelData
    }
}
