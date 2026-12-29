// A QueMusic lyrics plugin is a QML UI package: the daemon never runs it.
// This fixture only has to exist for the store and the catalog.
import QtQuick

Item {
    id: root
    property var lyricsModel: []
    property real position: 0
    property string title: ""
    property string artist: ""
    Text {
        anchors.centerIn: parent
        text: root.title + " " + root.artist
    }
}
