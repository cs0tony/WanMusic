// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 QueMusic Contributors
// Modified for WanMusic.

pragma Singleton
import QtQuick

QtObject {
    readonly property FontLoader iconLoader: FontLoader {
        source: "qrc:/WanMusic/resources/fonts/lucide.ttf"
    }
    readonly property FontLoader textLoader: FontLoader {
        source: "qrc:/WanMusic/resources/fonts/Figtree.otf"
    }

    readonly property string icon: iconLoader.name
    readonly property string text: textLoader.name
}
