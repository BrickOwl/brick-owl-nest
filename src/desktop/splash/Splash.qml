// Copyright (C) 2026 Brick Owl Ltd
// SPDX-License-Identifier: GPL-3.0-only

import QtQuick

// The start-up splash. Everything that moves here is an Animator, which runs on the scene
// graph's render thread: the splash keeps moving while the app loads on the main thread.

Item {
    id: root
    width: 560
    height: 340

    readonly property string displayFont: Qt.platform.os === "windows" ? "Segoe UI Variable Display"
                                                                         : "Inter"

    ShaderEffect {
        id: background
        anchors.fill: parent
        property real time: 0
        property real aspect: width / height
        fragmentShader: "qrc:/splash/splash.frag.qsb"
    }
    UniformAnimator {
        target: background
        uniform: "time"
        from: 0
        to: 3600
        duration: 3600 * 1000
        running: true
    }

    // the glass edge
    Rectangle {
        anchors.fill: parent
        color: "transparent"
        border.width: 1
        border.color: Qt.rgba(1, 1, 1, 0.35)
    }

    Item {
        id: content
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.verticalCenter: parent.verticalCenter
        anchors.verticalCenterOffset: -18
        width: parent.width
        height: logo.height + 18 + title.height
        opacity: 0
        scale: 0.96

        Image {
            id: logo
            anchors.horizontalCenter: parent.horizontalCenter
            width: 88
            height: 88
            source: "qrc:/assets/generated-app-icons/brickstore.png"
            sourceSize: Qt.size(176, 176)
            smooth: true
            mipmap: true
        }
        // a faint deep-blue copy one pixel down, so the white title stays crisp where the
        // waves behind it are at their lightest
        Text {
            anchors.horizontalCenter: title.horizontalCenter
            y: title.y + 1
            text: title.text
            color: Qt.rgba(0.02, 0.35, 0.55, 0.35)
            font: title.font
            renderType: title.renderType
        }
        Text {
            id: title
            anchors.top: logo.bottom
            anchors.topMargin: 18
            anchors.horizontalCenter: parent.horizontalCenter
            text: "Brick Owl Nest"
            color: "white" // as on the brickowl.com header
            font.family: root.displayFont
            font.pixelSize: 27
            font.weight: Font.DemiBold
            font.letterSpacing: -0.3
            renderType: Text.QtRendering
        }
    }
    OpacityAnimator {
        target: content
        from: 0
        to: 1
        duration: 700
        easing.type: Easing.OutCubic
        running: true
    }
    ScaleAnimator {
        target: content
        from: 0.96
        to: 1
        duration: 1100
        easing.type: Easing.OutCubic
        running: true
    }

    // the loading indicator: a light gliding along a hairline
    Item {
        id: track
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 38
        width: 120
        height: 2
        clip: true
        opacity: 0

        Rectangle {
            anchors.fill: parent
            radius: 1
            color: Qt.rgba(1, 1, 1, 0.25)
        }
        Rectangle {
            id: glide
            width: 44
            height: parent.height
            radius: 1
            gradient: Gradient {
                orientation: Gradient.Horizontal
                GradientStop { position: 0; color: Qt.rgba(1, 1, 1, 0) }
                GradientStop { position: 0.5; color: Qt.rgba(1, 1, 1, 0.95) }
                GradientStop { position: 1; color: Qt.rgba(1, 1, 1, 0) }
            }
        }
        XAnimator {
            target: glide
            from: -glide.width
            to: track.width
            duration: 1200
            loops: Animation.Infinite
            easing.type: Easing.InOutSine
            running: true
        }
    }
    OpacityAnimator {
        target: track
        from: 0
        to: 1
        duration: 500
        running: true
    }
}
