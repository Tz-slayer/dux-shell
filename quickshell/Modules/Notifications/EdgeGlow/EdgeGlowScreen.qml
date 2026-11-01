pragma ComponentBehavior: Bound

import QtQuick
import Quickshell

Scope {
    id: root

    required property var screen

    Variants {
        model: ["left", "right"]

        delegate: EdgeGlowWindow {
            required property string modelData

            targetScreen: root.screen
            nearLeft: modelData === "left"
        }
    }
}
