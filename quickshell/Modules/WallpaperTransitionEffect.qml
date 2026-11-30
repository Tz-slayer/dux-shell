import QtQuick

// Shared wallpaper transition renderer. The live wallpaper window and the
// settings preview both drive this, so the preview cannot drift from the real
// transition.
Item {
    id: root
    property string transitionType: "fade"
    property var sourceA: null
    property var sourceB: null
    property string type: ""
    property var params: ({})
    property var source1: null
    property var source2: null
    readonly property string effectiveType: type !== "" ? type : transitionType
    readonly property var _sourceA: source1 ?? sourceA
    readonly property var _sourceB: source2 ?? sourceB
    readonly property real _smoothness: params?.smoothness ?? smoothness
    readonly property real _direction: params?.direction ?? direction
    readonly property real _centerX: params?.centerX ?? centerX
    readonly property real _centerY: params?.centerY ?? centerY
    readonly property real _stripesCount: params?.stripeCount ?? stripesCount
    readonly property real _stripesAngle: params?.angle ?? stripesAngle
    readonly property real _seed: params?.seed ?? seed
    readonly property int status: effectLoader.item ? (effectLoader.item.status ?? ShaderEffect.Compiled) : ShaderEffect.Compiled
    property real progress: 0
    property real smoothness: 0.1
    property real direction: 0
    property real centerX: 0.5
    property real centerY: 0.5
    property real stripesCount: 16
    property real stripesAngle: 0
    property real seed: 0
    property real fillMode: 0
    property vector4d fillColor: Qt.vector4d(0, 0, 0, 1)
    property real imageWidth: width
    property real imageHeight: height
    property real screenWidth: width
    property real screenHeight: height
    readonly property real aspectRatio: width / Math.max(1, height)

    function sandStyleFor(type) {
        switch (type) {
        case "sand bloom":
            return 0;
        case "sand maelstrom":
            return 4;
        case "sand murmuration":
            return 7;
        case "sand donut":
            return 8;
        case "sand globe":
            return 10;
        case "sand helix":
            return 11;
        case "sand galaxy":
            return 12;
        case "sand mobius":
            return 13;
        case "sand tornado":
            return 14;
        default:
            return 0;
        }
    }

    Loader {
        id: effectLoader
        anchors.fill: parent
        sourceComponent: {
            switch (root.effectiveType) {
            case "wipe":
                return wipeComp;
            case "disc":
                return discComp;
            case "stripes":
                return stripesComp;
            case "iris bloom":
                return irisComp;
            case "pixelate":
                return pixelateComp;
            case "portal":
                return portalComp;
            case "crosswarp":
                return crosswarpComp;
            case "flyeye":
                return flyeyeComp;
            case "glass warp":
                return glasswarpComp;
            case "heat melt":
                return heatmeltComp;
            case "morph":
                return morphComp;
            case "wave warp":
                return wavewarpComp;
            case "colour distance":
                return colourdistanceComp;
            case "dissolve":
                return dissolveComp;
            case "overexposure":
                return overexposureComp;
            case "perlin":
                return perlinComp;
            case "pixel fade wave":
                return pixelfadewaveComp;
            case "soft warp fade":
                return softwarpfadeComp;
            case "static fade":
                return staticfadeComp;
            case "bounce":
                return bounceComp;
            case "polar function":
                return polarfunctionComp;
            case "ripple":
                return rippleComp;
            case "snap":
                return snapComp;
            case "inkwell drop":
                return inkwelldropComp;
            case "plasma flow":
                return plasmaflowComp;
            case "voronoi shatter":
                return voronoishatterComp;
            case "ink splash":
                return inksplashComp;
            case "glitch":
                return glitchComp;
            case "smoke":
                return smokeComp;
            case "chromatic bloom":
                return chromaticbloomComp;
            case "directional scaled":
                return directionalscaledComp;
            case "fade color":
                return fadecolorComp;
            case "glitch displace":
                return glitchdisplaceComp;
            case "mosaic tumble":
                return mosaictumbleComp;
            case "parametric glitch":
                return parametricglitchComp;
            case "puzzle right":
                return puzzlerightComp;
            case "zoom blur pull":
                return zoomblurpullComp;
            case "sand bloom":
            case "sand maelstrom":
            case "sand murmuration":
            case "sand donut":
            case "sand globe":
            case "sand helix":
            case "sand galaxy":
            case "sand mobius":
            case "sand tornado":
                return sandComp;
            case "crosshatch":
                return crosshatchComp;
            case "polka dots curtain":
                return polkaComp;
            case "random squares":
                return randomSquaresComp;
            case "tiles":
                return tilesComp;
            case "fade":
                return fadeComp;
            default:
                return null;
            }
        }
    }

    Component {
        id: fadeComp
        ShaderEffect {
            anchors.fill: parent
            property variant source1: root._sourceA
            property variant source2: root._sourceB
            property real progress: root.progress
            property real fillMode: root.fillMode
            property vector4d fillColor: root.fillColor
            property real imageWidth1: root.imageWidth
            property real imageHeight1: root.imageHeight
            property real imageWidth2: root.imageWidth
            property real imageHeight2: root.imageHeight
            property real screenWidth: root.screenWidth
            property real screenHeight: root.screenHeight
            property real scrollX: 50
            property real scrollY: 50
            fragmentShader: Qt.resolvedUrl("../Shaders/qsb/wp_fade.frag.qsb")
        }
    }

    Component {
        id: wipeComp
        ShaderEffect {
            anchors.fill: parent
            property variant source1: root._sourceA
            property variant source2: root._sourceB
            property real progress: root.progress
            property real smoothness: root._smoothness
            property real direction: root._direction
            property real fillMode: root.fillMode
            property vector4d fillColor: root.fillColor
            property real imageWidth1: root.imageWidth
            property real imageHeight1: root.imageHeight
            property real imageWidth2: root.imageWidth
            property real imageHeight2: root.imageHeight
            property real screenWidth: root.screenWidth
            property real screenHeight: root.screenHeight
            fragmentShader: Qt.resolvedUrl("../Shaders/qsb/wp_wipe.frag.qsb")
        }
    }

    Component {
        id: discComp
        ShaderEffect {
            anchors.fill: parent
            property variant source1: root._sourceA
            property variant source2: root._sourceB
            property real progress: root.progress
            property real smoothness: root._smoothness
            property real aspectRatio: root.aspectRatio
            property real centerX: root._centerX
            property real centerY: root._centerY
            property real fillMode: root.fillMode
            property vector4d fillColor: root.fillColor
            property real imageWidth1: root.imageWidth
            property real imageHeight1: root.imageHeight
            property real imageWidth2: root.imageWidth
            property real imageHeight2: root.imageHeight
            property real screenWidth: root.screenWidth
            property real screenHeight: root.screenHeight
            fragmentShader: Qt.resolvedUrl("../Shaders/qsb/wp_disc.frag.qsb")
        }
    }

    Component {
        id: stripesComp
        ShaderEffect {
            anchors.fill: parent
            property variant source1: root._sourceA
            property variant source2: root._sourceB
            property real progress: root.progress
            property real smoothness: root._smoothness
            property real aspectRatio: root.aspectRatio
            property real stripeCount: root._stripesCount
            property real angle: root._stripesAngle
            property real fillMode: root.fillMode
            property vector4d fillColor: root.fillColor
            property real imageWidth1: root.imageWidth
            property real imageHeight1: root.imageHeight
            property real imageWidth2: root.imageWidth
            property real imageHeight2: root.imageHeight
            property real screenWidth: root.screenWidth
            property real screenHeight: root.screenHeight
            fragmentShader: Qt.resolvedUrl("../Shaders/qsb/wp_stripes.frag.qsb")
        }
    }

    Component {
        id: irisComp
        ShaderEffect {
            anchors.fill: parent
            property variant source1: root._sourceA
            property variant source2: root._sourceB
            property real progress: root.progress
            property real smoothness: root._smoothness
            property real centerX: root._centerX
            property real centerY: root._centerY
            property real aspectRatio: root.aspectRatio
            property real fillMode: root.fillMode
            property vector4d fillColor: root.fillColor
            property real imageWidth1: root.imageWidth
            property real imageHeight1: root.imageHeight
            property real imageWidth2: root.imageWidth
            property real imageHeight2: root.imageHeight
            property real screenWidth: root.screenWidth
            property real screenHeight: root.screenHeight
            fragmentShader: Qt.resolvedUrl("../Shaders/qsb/wp_iris_bloom.frag.qsb")
        }
    }

    Component {
        id: pixelateComp
        ShaderEffect {
            anchors.fill: parent
            property variant source1: root._sourceA
            property variant source2: root._sourceB
            property real progress: root.progress
            property real smoothness: root._smoothness
            property real fillMode: root.fillMode
            property vector4d fillColor: root.fillColor
            property real imageWidth1: root.imageWidth
            property real imageHeight1: root.imageHeight
            property real imageWidth2: root.imageWidth
            property real imageHeight2: root.imageHeight
            property real screenWidth: root.screenWidth
            property real screenHeight: root.screenHeight
            property real centerX: root._centerX
            property real centerY: root._centerY
            property real aspectRatio: root.aspectRatio
            fragmentShader: Qt.resolvedUrl("../Shaders/qsb/wp_pixelate.frag.qsb")
        }
    }

    Component {
        id: portalComp
        ShaderEffect {
            anchors.fill: parent
            property variant source1: root._sourceA
            property variant source2: root._sourceB
            property real progress: root.progress
            property real smoothness: root._smoothness
            property real aspectRatio: root.aspectRatio
            property real centerX: root._centerX
            property real centerY: root._centerY
            property real fillMode: root.fillMode
            property vector4d fillColor: root.fillColor
            property real imageWidth1: root.imageWidth
            property real imageHeight1: root.imageHeight
            property real imageWidth2: root.imageWidth
            property real imageHeight2: root.imageHeight
            property real screenWidth: root.screenWidth
            property real screenHeight: root.screenHeight
            fragmentShader: Qt.resolvedUrl("../Shaders/qsb/wp_portal.frag.qsb")
        }
    }

    Component {
        id: crosshatchComp
        ShaderEffect {
            anchors.fill: parent
            property variant source1: root._sourceA
            property variant source2: root._sourceB
            property real progress: root.progress
            property real fillMode: root.fillMode
            property vector4d fillColor: root.fillColor
            property real imageWidth1: root.imageWidth
            property real imageHeight1: root.imageHeight
            property real imageWidth2: root.imageWidth
            property real imageHeight2: root.imageHeight
            property real screenWidth: root.screenWidth
            property real screenHeight: root.screenHeight
            fragmentShader: Qt.resolvedUrl("../Shaders/qsb/wp_crosshatch.frag.qsb")
        }
    }

    Component {
        id: polkaComp
        ShaderEffect {
            anchors.fill: parent
            property variant source1: root._sourceA
            property variant source2: root._sourceB
            property real progress: root.progress
            property real fillMode: root.fillMode
            property vector4d fillColor: root.fillColor
            property real imageWidth1: root.imageWidth
            property real imageHeight1: root.imageHeight
            property real imageWidth2: root.imageWidth
            property real imageHeight2: root.imageHeight
            property real screenWidth: root.screenWidth
            property real screenHeight: root.screenHeight
            fragmentShader: Qt.resolvedUrl("../Shaders/qsb/wp_polka-dots-curtain.frag.qsb")
        }
    }

    Component {
        id: randomSquaresComp
        ShaderEffect {
            anchors.fill: parent
            property variant source1: root._sourceA
            property variant source2: root._sourceB
            property real progress: root.progress
            property real fillMode: root.fillMode
            property vector4d fillColor: root.fillColor
            property real imageWidth1: root.imageWidth
            property real imageHeight1: root.imageHeight
            property real imageWidth2: root.imageWidth
            property real imageHeight2: root.imageHeight
            property real screenWidth: root.screenWidth
            property real screenHeight: root.screenHeight
            fragmentShader: Qt.resolvedUrl("../Shaders/qsb/wp_random-squares.frag.qsb")
        }
    }

    Component {
        id: crosswarpComp
        ShaderEffect {
            anchors.fill: parent
            property variant source1: root._sourceA
            property variant source2: root._sourceB
            property real progress: root.progress
            property real fillMode: root.fillMode
            property vector4d fillColor: root.fillColor
            property real imageWidth1: root.imageWidth
            property real imageHeight1: root.imageHeight
            property real imageWidth2: root.imageWidth
            property real imageHeight2: root.imageHeight
            property real screenWidth: root.screenWidth
            property real screenHeight: root.screenHeight
            fragmentShader: Qt.resolvedUrl("../Shaders/qsb/wp_crosswarp.frag.qsb")
        }
    }

    Component {
        id: flyeyeComp
        ShaderEffect {
            anchors.fill: parent
            property variant source1: root._sourceA
            property variant source2: root._sourceB
            property real progress: root.progress
            property real fillMode: root.fillMode
            property vector4d fillColor: root.fillColor
            property real imageWidth1: root.imageWidth
            property real imageHeight1: root.imageHeight
            property real imageWidth2: root.imageWidth
            property real imageHeight2: root.imageHeight
            property real screenWidth: root.screenWidth
            property real screenHeight: root.screenHeight
            fragmentShader: Qt.resolvedUrl("../Shaders/qsb/wp_flyeye.frag.qsb")
        }
    }

    Component {
        id: glasswarpComp
        ShaderEffect {
            anchors.fill: parent
            property variant source1: root._sourceA
            property variant source2: root._sourceB
            property real progress: root.progress
            property real fillMode: root.fillMode
            property vector4d fillColor: root.fillColor
            property real imageWidth1: root.imageWidth
            property real imageHeight1: root.imageHeight
            property real imageWidth2: root.imageWidth
            property real imageHeight2: root.imageHeight
            property real screenWidth: root.screenWidth
            property real screenHeight: root.screenHeight
            fragmentShader: Qt.resolvedUrl("../Shaders/qsb/wp_glass-warp.frag.qsb")
        }
    }

    Component {
        id: heatmeltComp
        ShaderEffect {
            anchors.fill: parent
            property variant source1: root._sourceA
            property variant source2: root._sourceB
            property real progress: root.progress
            property real fillMode: root.fillMode
            property vector4d fillColor: root.fillColor
            property real imageWidth1: root.imageWidth
            property real imageHeight1: root.imageHeight
            property real imageWidth2: root.imageWidth
            property real imageHeight2: root.imageHeight
            property real screenWidth: root.screenWidth
            property real screenHeight: root.screenHeight
            fragmentShader: Qt.resolvedUrl("../Shaders/qsb/wp_heat-melt.frag.qsb")
        }
    }

    Component {
        id: morphComp
        ShaderEffect {
            anchors.fill: parent
            property variant source1: root._sourceA
            property variant source2: root._sourceB
            property real progress: root.progress
            property real fillMode: root.fillMode
            property vector4d fillColor: root.fillColor
            property real imageWidth1: root.imageWidth
            property real imageHeight1: root.imageHeight
            property real imageWidth2: root.imageWidth
            property real imageHeight2: root.imageHeight
            property real screenWidth: root.screenWidth
            property real screenHeight: root.screenHeight
            fragmentShader: Qt.resolvedUrl("../Shaders/qsb/wp_morph.frag.qsb")
        }
    }

    Component {
        id: wavewarpComp
        ShaderEffect {
            anchors.fill: parent
            property variant source1: root._sourceA
            property variant source2: root._sourceB
            property real progress: root.progress
            property real fillMode: root.fillMode
            property vector4d fillColor: root.fillColor
            property real imageWidth1: root.imageWidth
            property real imageHeight1: root.imageHeight
            property real imageWidth2: root.imageWidth
            property real imageHeight2: root.imageHeight
            property real screenWidth: root.screenWidth
            property real screenHeight: root.screenHeight
            fragmentShader: Qt.resolvedUrl("../Shaders/qsb/wp_wave-warp.frag.qsb")
        }
    }

    Component {
        id: colourdistanceComp
        ShaderEffect {
            anchors.fill: parent
            property variant source1: root._sourceA
            property variant source2: root._sourceB
            property real progress: root.progress
            property real fillMode: root.fillMode
            property vector4d fillColor: root.fillColor
            property real imageWidth1: root.imageWidth
            property real imageHeight1: root.imageHeight
            property real imageWidth2: root.imageWidth
            property real imageHeight2: root.imageHeight
            property real screenWidth: root.screenWidth
            property real screenHeight: root.screenHeight
            fragmentShader: Qt.resolvedUrl("../Shaders/qsb/wp_colour-distance.frag.qsb")
        }
    }

    Component {
        id: dissolveComp
        ShaderEffect {
            anchors.fill: parent
            property variant source1: root._sourceA
            property variant source2: root._sourceB
            property real progress: root.progress
            property real fillMode: root.fillMode
            property vector4d fillColor: root.fillColor
            property real imageWidth1: root.imageWidth
            property real imageHeight1: root.imageHeight
            property real imageWidth2: root.imageWidth
            property real imageHeight2: root.imageHeight
            property real screenWidth: root.screenWidth
            property real screenHeight: root.screenHeight
            fragmentShader: Qt.resolvedUrl("../Shaders/qsb/wp_dissolve.frag.qsb")
        }
    }

    Component {
        id: overexposureComp
        ShaderEffect {
            anchors.fill: parent
            property variant source1: root._sourceA
            property variant source2: root._sourceB
            property real progress: root.progress
            property real fillMode: root.fillMode
            property vector4d fillColor: root.fillColor
            property real imageWidth1: root.imageWidth
            property real imageHeight1: root.imageHeight
            property real imageWidth2: root.imageWidth
            property real imageHeight2: root.imageHeight
            property real screenWidth: root.screenWidth
            property real screenHeight: root.screenHeight
            fragmentShader: Qt.resolvedUrl("../Shaders/qsb/wp_overexposure.frag.qsb")
        }
    }

    Component {
        id: perlinComp
        ShaderEffect {
            anchors.fill: parent
            property variant source1: root._sourceA
            property variant source2: root._sourceB
            property real progress: root.progress
            property real fillMode: root.fillMode
            property vector4d fillColor: root.fillColor
            property real imageWidth1: root.imageWidth
            property real imageHeight1: root.imageHeight
            property real imageWidth2: root.imageWidth
            property real imageHeight2: root.imageHeight
            property real screenWidth: root.screenWidth
            property real screenHeight: root.screenHeight
            fragmentShader: Qt.resolvedUrl("../Shaders/qsb/wp_perlin.frag.qsb")
        }
    }

    Component {
        id: pixelfadewaveComp
        ShaderEffect {
            anchors.fill: parent
            property variant source1: root._sourceA
            property variant source2: root._sourceB
            property real progress: root.progress
            property real fillMode: root.fillMode
            property vector4d fillColor: root.fillColor
            property real imageWidth1: root.imageWidth
            property real imageHeight1: root.imageHeight
            property real imageWidth2: root.imageWidth
            property real imageHeight2: root.imageHeight
            property real screenWidth: root.screenWidth
            property real screenHeight: root.screenHeight
            fragmentShader: Qt.resolvedUrl("../Shaders/qsb/wp_pixel-fade-wave.frag.qsb")
        }
    }

    Component {
        id: softwarpfadeComp
        ShaderEffect {
            anchors.fill: parent
            property variant source1: root._sourceA
            property variant source2: root._sourceB
            property real progress: root.progress
            property real fillMode: root.fillMode
            property vector4d fillColor: root.fillColor
            property real imageWidth1: root.imageWidth
            property real imageHeight1: root.imageHeight
            property real imageWidth2: root.imageWidth
            property real imageHeight2: root.imageHeight
            property real screenWidth: root.screenWidth
            property real screenHeight: root.screenHeight
            fragmentShader: Qt.resolvedUrl("../Shaders/qsb/wp_soft-warp-fade.frag.qsb")
        }
    }

    Component {
        id: staticfadeComp
        ShaderEffect {
            anchors.fill: parent
            property variant source1: root._sourceA
            property variant source2: root._sourceB
            property real progress: root.progress
            property real fillMode: root.fillMode
            property vector4d fillColor: root.fillColor
            property real imageWidth1: root.imageWidth
            property real imageHeight1: root.imageHeight
            property real imageWidth2: root.imageWidth
            property real imageHeight2: root.imageHeight
            property real screenWidth: root.screenWidth
            property real screenHeight: root.screenHeight
            fragmentShader: Qt.resolvedUrl("../Shaders/qsb/wp_static-fade.frag.qsb")
        }
    }

    Component {
        id: bounceComp
        ShaderEffect {
            anchors.fill: parent
            property variant source1: root._sourceA
            property variant source2: root._sourceB
            property real progress: root.progress
            property real fillMode: root.fillMode
            property vector4d fillColor: root.fillColor
            property real imageWidth1: root.imageWidth
            property real imageHeight1: root.imageHeight
            property real imageWidth2: root.imageWidth
            property real imageHeight2: root.imageHeight
            property real screenWidth: root.screenWidth
            property real screenHeight: root.screenHeight
            fragmentShader: Qt.resolvedUrl("../Shaders/qsb/wp_bounce.frag.qsb")
        }
    }

    Component {
        id: polarfunctionComp
        ShaderEffect {
            anchors.fill: parent
            property variant source1: root._sourceA
            property variant source2: root._sourceB
            property real progress: root.progress
            property real fillMode: root.fillMode
            property vector4d fillColor: root.fillColor
            property real imageWidth1: root.imageWidth
            property real imageHeight1: root.imageHeight
            property real imageWidth2: root.imageWidth
            property real imageHeight2: root.imageHeight
            property real screenWidth: root.screenWidth
            property real screenHeight: root.screenHeight
            fragmentShader: Qt.resolvedUrl("../Shaders/qsb/wp_polar-function.frag.qsb")
        }
    }

    Component {
        id: rippleComp
        ShaderEffect {
            anchors.fill: parent
            property variant source1: root._sourceA
            property variant source2: root._sourceB
            property real progress: root.progress
            property real fillMode: root.fillMode
            property vector4d fillColor: root.fillColor
            property real imageWidth1: root.imageWidth
            property real imageHeight1: root.imageHeight
            property real imageWidth2: root.imageWidth
            property real imageHeight2: root.imageHeight
            property real screenWidth: root.screenWidth
            property real screenHeight: root.screenHeight
            fragmentShader: Qt.resolvedUrl("../Shaders/qsb/wp_ripple.frag.qsb")
        }
    }

    Component {
        id: snapComp
        ShaderEffect {
            anchors.fill: parent
            property variant source1: root._sourceA
            property variant source2: root._sourceB
            property real progress: root.progress
            property real fillMode: root.fillMode
            property vector4d fillColor: root.fillColor
            property real imageWidth1: root.imageWidth
            property real imageHeight1: root.imageHeight
            property real imageWidth2: root.imageWidth
            property real imageHeight2: root.imageHeight
            property real screenWidth: root.screenWidth
            property real screenHeight: root.screenHeight
            fragmentShader: Qt.resolvedUrl("../Shaders/qsb/wp_snap.frag.qsb")
        }
    }

    Component {
        id: inkwelldropComp
        ShaderEffect {
            anchors.fill: parent
            property variant source1: root._sourceA
            property variant source2: root._sourceB
            property real progress: root.progress
            property real fillMode: root.fillMode
            property vector4d fillColor: root.fillColor
            property real imageWidth1: root.imageWidth
            property real imageHeight1: root.imageHeight
            property real imageWidth2: root.imageWidth
            property real imageHeight2: root.imageHeight
            property real screenWidth: root.screenWidth
            property real screenHeight: root.screenHeight
            fragmentShader: Qt.resolvedUrl("../Shaders/qsb/wp_inkwell-drop.frag.qsb")
        }
    }

    Component {
        id: plasmaflowComp
        ShaderEffect {
            anchors.fill: parent
            property variant source1: root._sourceA
            property variant source2: root._sourceB
            property real progress: root.progress
            property real fillMode: root.fillMode
            property vector4d fillColor: root.fillColor
            property real imageWidth1: root.imageWidth
            property real imageHeight1: root.imageHeight
            property real imageWidth2: root.imageWidth
            property real imageHeight2: root.imageHeight
            property real screenWidth: root.screenWidth
            property real screenHeight: root.screenHeight
            fragmentShader: Qt.resolvedUrl("../Shaders/qsb/wp_plasma-flow.frag.qsb")
        }
    }

    Component {
        id: voronoishatterComp
        ShaderEffect {
            anchors.fill: parent
            property variant source1: root._sourceA
            property variant source2: root._sourceB
            property real progress: root.progress
            property real fillMode: root.fillMode
            property vector4d fillColor: root.fillColor
            property real imageWidth1: root.imageWidth
            property real imageHeight1: root.imageHeight
            property real imageWidth2: root.imageWidth
            property real imageHeight2: root.imageHeight
            property real screenWidth: root.screenWidth
            property real screenHeight: root.screenHeight
            fragmentShader: Qt.resolvedUrl("../Shaders/qsb/wp_voronoi-shatter.frag.qsb")
        }
    }

    Component {
        id: inksplashComp
        ShaderEffect {
            anchors.fill: parent
            property variant source1: root._sourceA
            property variant source2: root._sourceB
            property real progress: root.progress
            property real fillMode: root.fillMode
            property vector4d fillColor: root.fillColor
            property real imageWidth1: root.imageWidth
            property real imageHeight1: root.imageHeight
            property real imageWidth2: root.imageWidth
            property real imageHeight2: root.imageHeight
            property real screenWidth: root.screenWidth
            property real screenHeight: root.screenHeight
            fragmentShader: Qt.resolvedUrl("../Shaders/qsb/wp_ink-splash.frag.qsb")
        }
    }

    Component {
        id: glitchComp
        ShaderEffect {
            anchors.fill: parent
            property variant source1: root._sourceA
            property variant source2: root._sourceB
            property real progress: root.progress
            property real fillMode: root.fillMode
            property vector4d fillColor: root.fillColor
            property real imageWidth1: root.imageWidth
            property real imageHeight1: root.imageHeight
            property real imageWidth2: root.imageWidth
            property real imageHeight2: root.imageHeight
            property real screenWidth: root.screenWidth
            property real screenHeight: root.screenHeight
            fragmentShader: Qt.resolvedUrl("../Shaders/qsb/wp_glitch.frag.qsb")
        }
    }

    Component {
        id: smokeComp
        ShaderEffect {
            anchors.fill: parent
            property variant source1: root._sourceA
            property variant source2: root._sourceB
            property real progress: root.progress
            property real fillMode: root.fillMode
            property vector4d fillColor: root.fillColor
            property real imageWidth1: root.imageWidth
            property real imageHeight1: root.imageHeight
            property real imageWidth2: root.imageWidth
            property real imageHeight2: root.imageHeight
            property real screenWidth: root.screenWidth
            property real screenHeight: root.screenHeight
            fragmentShader: Qt.resolvedUrl("../Shaders/qsb/wp_smoke.frag.qsb")
        }
    }

    Component {
        id: chromaticbloomComp
        ShaderEffect {
            anchors.fill: parent
            property variant source1: root._sourceA
            property variant source2: root._sourceB
            property real progress: root.progress
            property real fillMode: root.fillMode
            property vector4d fillColor: root.fillColor
            property real imageWidth1: root.imageWidth
            property real imageHeight1: root.imageHeight
            property real imageWidth2: root.imageWidth
            property real imageHeight2: root.imageHeight
            property real screenWidth: root.screenWidth
            property real screenHeight: root.screenHeight
            fragmentShader: Qt.resolvedUrl("../Shaders/qsb/wp_chromatic-bloom.frag.qsb")
        }
    }

    Component {
        id: directionalscaledComp
        ShaderEffect {
            anchors.fill: parent
            property variant source1: root._sourceA
            property variant source2: root._sourceB
            property real progress: root.progress
            property real fillMode: root.fillMode
            property vector4d fillColor: root.fillColor
            property real imageWidth1: root.imageWidth
            property real imageHeight1: root.imageHeight
            property real imageWidth2: root.imageWidth
            property real imageHeight2: root.imageHeight
            property real screenWidth: root.screenWidth
            property real screenHeight: root.screenHeight
            fragmentShader: Qt.resolvedUrl("../Shaders/qsb/wp_directional-scaled.frag.qsb")
        }
    }

    Component {
        id: fadecolorComp
        ShaderEffect {
            anchors.fill: parent
            property variant source1: root._sourceA
            property variant source2: root._sourceB
            property real progress: root.progress
            property real fillMode: root.fillMode
            property vector4d fillColor: root.fillColor
            property real imageWidth1: root.imageWidth
            property real imageHeight1: root.imageHeight
            property real imageWidth2: root.imageWidth
            property real imageHeight2: root.imageHeight
            property real screenWidth: root.screenWidth
            property real screenHeight: root.screenHeight
            fragmentShader: Qt.resolvedUrl("../Shaders/qsb/wp_fade-color.frag.qsb")
        }
    }

    Component {
        id: glitchdisplaceComp
        ShaderEffect {
            anchors.fill: parent
            property variant source1: root._sourceA
            property variant source2: root._sourceB
            property real progress: root.progress
            property real fillMode: root.fillMode
            property vector4d fillColor: root.fillColor
            property real imageWidth1: root.imageWidth
            property real imageHeight1: root.imageHeight
            property real imageWidth2: root.imageWidth
            property real imageHeight2: root.imageHeight
            property real screenWidth: root.screenWidth
            property real screenHeight: root.screenHeight
            fragmentShader: Qt.resolvedUrl("../Shaders/qsb/wp_glitch-displace.frag.qsb")
        }
    }

    Component {
        id: mosaictumbleComp
        ShaderEffect {
            anchors.fill: parent
            property variant source1: root._sourceA
            property variant source2: root._sourceB
            property real progress: root.progress
            property real fillMode: root.fillMode
            property vector4d fillColor: root.fillColor
            property real imageWidth1: root.imageWidth
            property real imageHeight1: root.imageHeight
            property real imageWidth2: root.imageWidth
            property real imageHeight2: root.imageHeight
            property real screenWidth: root.screenWidth
            property real screenHeight: root.screenHeight
            fragmentShader: Qt.resolvedUrl("../Shaders/qsb/wp_mosaic-tumble.frag.qsb")
        }
    }

    Component {
        id: parametricglitchComp
        ShaderEffect {
            anchors.fill: parent
            property variant source1: root._sourceA
            property variant source2: root._sourceB
            property real progress: root.progress
            property real fillMode: root.fillMode
            property vector4d fillColor: root.fillColor
            property real imageWidth1: root.imageWidth
            property real imageHeight1: root.imageHeight
            property real imageWidth2: root.imageWidth
            property real imageHeight2: root.imageHeight
            property real screenWidth: root.screenWidth
            property real screenHeight: root.screenHeight
            fragmentShader: Qt.resolvedUrl("../Shaders/qsb/wp_parametric-glitch.frag.qsb")
        }
    }

    Component {
        id: puzzlerightComp
        ShaderEffect {
            anchors.fill: parent
            property variant source1: root._sourceA
            property variant source2: root._sourceB
            property real progress: root.progress
            property real fillMode: root.fillMode
            property vector4d fillColor: root.fillColor
            property real imageWidth1: root.imageWidth
            property real imageHeight1: root.imageHeight
            property real imageWidth2: root.imageWidth
            property real imageHeight2: root.imageHeight
            property real screenWidth: root.screenWidth
            property real screenHeight: root.screenHeight
            fragmentShader: Qt.resolvedUrl("../Shaders/qsb/wp_puzzle-right.frag.qsb")
        }
    }

    Component {
        id: zoomblurpullComp
        ShaderEffect {
            anchors.fill: parent
            property variant source1: root._sourceA
            property variant source2: root._sourceB
            property real progress: root.progress
            property real fillMode: root.fillMode
            property vector4d fillColor: root.fillColor
            property real imageWidth1: root.imageWidth
            property real imageHeight1: root.imageHeight
            property real imageWidth2: root.imageWidth
            property real imageHeight2: root.imageHeight
            property real screenWidth: root.screenWidth
            property real screenHeight: root.screenHeight
            fragmentShader: Qt.resolvedUrl("../Shaders/qsb/wp_zoom-blur-pull.frag.qsb")
        }
    }

    Component {
        id: sandComp
        Item {
            anchors.fill: parent

            Loader {
                id: sandLoader

                anchors.fill: parent
                source: Qt.resolvedUrl("WallpaperSandTransition.qml")
                onLoaded: {
                    item.transitionRoot = root;
                    item.anchors.fill = sandLoader;
                }
            }

            // The grain pass needs a native mesh module; without it the base
            // dissolve still plays, and a failed load falls back to a crossfade.
            Loader {
                anchors.fill: parent
                active: sandLoader.status === Loader.Error
                sourceComponent: fadeComp
            }
        }
    }

    Component {
        id: tilesComp
        ShaderEffect {
            anchors.fill: parent
            property variant source1: root._sourceA
            property variant source2: root._sourceB
            property real progress: root.progress
            property real seed: root._seed
            property real smoothness: root._smoothness
            property real aspectRatio: root.aspectRatio
            property real fillMode: root.fillMode
            property vector4d fillColor: root.fillColor
            property real imageWidth1: root.imageWidth
            property real imageHeight1: root.imageHeight
            property real imageWidth2: root.imageWidth
            property real imageHeight2: root.imageHeight
            property real screenWidth: root.screenWidth
            property real screenHeight: root.screenHeight
            fragmentShader: Qt.resolvedUrl("../Shaders/qsb/wp_tiles.frag.qsb")
        }
    }
}
