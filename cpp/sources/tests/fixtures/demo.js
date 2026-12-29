// SPDX-License-Identifier: Apache-2.0

const tracks = [
    { id: "t1", name: "Song 1", duration: 120000 },
    { id: "t2", name: "Song 2", duration: 120000 },
    { id: "t3", name: "Song 3", duration: 120000 }
];

// Read the live configuration so a running host sees changes.
export function cfg() {
    return [host.setting("apiKey"), host.language()].join("|");
}

export function home() {
    return { title: host.setting("greeting") || "Home", tracks };
}

const listener = {
    id: "me",
    name: "Demo Listener",
    imageUrl: "http://img.example/me.png"
};

export function account() {
    return host.storage.get("listenerId") === listener.id ? listener : null;
}

export function signIn() {
    host.storage.set("listenerId", listener.id);
    return account();
}

export function signOut() {
    host.storage.remove("listenerId");
    return true;
}

export function stream({ id, quality = "standard" }) {
    if (!tracks.some(track => track.id === id))
        throw Object.assign(new Error("Unknown track " + id), { code: "unavailable" });

    // All tracks share the descriptor used by the playback tests.
    return {
        url: "https://audio.example/tone.mp3",
        headers: { "X-Demo": "yes" },
        type: "mp3", bitRate: 320, size: 12345, quality,
        gain: -3.5, peak: 0.8
    };
}

export function lyrics(_request) {
    const words = [
        { start: 500, end: 1500, text: "he" },
        { start: 1500, end: 2500, text: "llo" }
    ];
    return {
        lrc: "[00:00.50]hello\n[00:03.00]world",
        translation: "[00:00.50]嗨",
        lines: [
            { start: 500, end: 2500, text: "hello", translation: "嗨", words },
            { start: 3000, end: 5000, text: "world" }
        ]
    };
}

const room = { id: "room", name: "Living room", active: true };
const player = { playing: true, trackId: "t1", position: 1000 };

export function remoteDevices() {
    return [room];
}

export function remoteState() {
    return { ...player, device: room.id, volume: 40, duration: 120000 };
}

export function remotePlay({ ids, start = 0, position = 0 }) {
    player.playing = true;
    player.trackId = ids[start] ?? ids[0];
    player.position = position;
    return ids.length;
}

export function remotePause() {
    player.playing = false;
    return true;
}
