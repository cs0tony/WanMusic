"""Create isolated LY46 packages and a file-backed market. No network or media."""
from pathlib import Path
import hashlib
import json
import sys
import zipfile

root = Path(sys.argv[1])
root.mkdir(parents=True, exist_ok=True)


def encode(value):
    return json.dumps(value, ensure_ascii=False).encode()


def archive(name, files):
    path = root / name
    with zipfile.ZipFile(path, 'w', zipfile.ZIP_DEFLATED) as package:
        for key, value in files.items():
            package.writestr(key, value)
    return {'download': name, 'sha256': hashlib.sha256(path.read_bytes()).hexdigest()}


def folder(name, files):
    target = root / name
    target.mkdir(exist_ok=True)
    for key, value in files.items():
        (target / key).write_bytes(value)


# A former JSON style must be rejected even when offered alongside a QML update.
retired = dict(id='retired', name='旧样式', type='lyrics', runtime='declarative',
               apiVersion=1, publisher='Studio', version='1.0.0', entry='style.json',
               permissions=['lyrics.style'], capabilities=['lyrics.style'], allowedHosts=[])
folder('invalid', {'manifest.json': encode(retired), 'style.json': encode({'fontSize': 34})})

moon = dict(apiVersion=1, name='月光歌词', type='lyrics', entry='Moon.qml', version='1.0.0', author='Studio')
moon_view = b"""import QtQuick
Item {
    id: moon
    objectName: "moon"
    property var lyricsModel: []
    property int lyricType: -1
    Text {
        anchors.centerIn: parent
        horizontalAlignment: Text.AlignHCenter
        color: "#9dcffa"
        font.bold: true
        font.pixelSize: 34
        text: moon.lyricsModel.length ? moon.lyricsModel[0].text : ""
    }
}
"""
folder('moon', {'info.json': encode(moon), moon['entry']: moon_view})
moon.update(version='1.1.0')
updated = archive('moon.zip', {'info.json': encode(moon), moon['entry']: moon_view.replace(b': 34', b': 36')})

qml = dict(apiVersion=1, name='海岸', type='lyrics', entry='海岸 #1.qml', version='1.2.3', author='Studio')
view = b'''import QtQuick
Rectangle {
    id: stage
    objectName: "coast"
    property var lyricsModel: []
    property int currentIndex: 0
    property real position: -1
    property bool openTranslate: false
    color: "#0c345b"
    Text {
        anchors.centerIn: parent
        color: "#a5e6e8"
        font.pixelSize: 40
        text: stage.lyricsModel.length ? stage.lyricsModel[0].text : ""
    }
}
'''
coast = archive('coast.zip', {'coast/info.json': encode(qml), 'coast/' + qml['entry']: view})
wrong = archive('function.zip', {'info.json': encode(dict(type='function', entry='a.js')), 'a.js': b''})
(root / 'index.json').write_bytes(encode({'plugins': [
    dict(id='function', name='非歌词插件', type='function', **wrong),
    dict(id='coast', **qml, **coast),
    dict(id='moon', **moon, **updated),
    dict(download='retired.wmpkg', **retired),
    dict(id='mismatch', name='类型不符样本', type='lyrics', **wrong),
]}))
