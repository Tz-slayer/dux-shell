pragma ComponentBehavior: Bound

import QtQuick
import Quickshell

// One glow pair per screen, so both side edges breathe.
Variants {
    model: Quickshell.screens

    delegate: EdgeGlowScreen {
        required property var modelData

        screen: modelData
    }
}
