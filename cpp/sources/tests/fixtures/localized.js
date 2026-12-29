// SPDX-License-Identifier: Apache-2.0

// The catalog translates its manifest independently of the plugin. When the
// host runs this module, a missing translation should keep the English label.
const songIds = ["t1", "t2", "t3"];

export function home() {
    const tracks = songIds.map((id, index) => ({
        id, name: host.t("Song " + (index + 1)), duration: 120000
    }));
    return { title: host.setting("greeting") || host.t("Home"), tracks };
}

export function cfg() {
    return host.setting("apiKey") + "|" + host.language();
}

export function account() {
    if (!host.storage.get("signedIn"))
        return null;
    return { id: "me", name: host.t("Demo Listener"), imageUrl: "http://img.example/me.png" };
}

export function signIn() {
    host.storage.set("signedIn", true);
    return account();
}

export function signOut() {
    host.storage.remove("signedIn");
    return true;
}

const tone = {
    url: "https://audio.example/tone.mp3", type: "mp3",
    headers: { "X-Demo": "yes" },
    bitRate: 320, size: 12345, peak: 0.8, gain: -3.5
};

export function stream({ id, quality = "standard" }) {
    if (songIds.includes(id))
        return { ...tone, quality };
    const error = new Error("Unknown track " + id);
    error.code = "unavailable";
    throw error;
}

export function lyrics(_request) {
    const greeting = {
        start: 500, end: 2500, text: "hello", translation: "嗨",
        words: [
            { start: 500, end: 1500, text: "he" },
            { start: 1500, end: 2500, text: "llo" }
        ]
    };
    return {
        lines: [greeting, { start: 3000, end: 5000, text: "world" }],
        lrc: "[00:00.50]hello\n[00:03.00]world",
        translation: "[00:00.50]" + greeting.translation
    };
}

const playback = {
    playing: true, trackId: songIds[0], position: 1000,
    device: "room", volume: 40, duration: 120000
};

export function remoteState() {
    return playback;
}

export function remoteDevices() {
    return [{ id: playback.device, name: host.t("Living room"), active: true }];
}

export function remotePlay({ ids, start = 0, position = 0 }) {
    playback.trackId = ids[start] ?? ids[0];
    playback.position = position;
    playback.playing = true;
    return ids.length;
}

export function remotePause() {
    playback.playing = false;
    return true;
}
