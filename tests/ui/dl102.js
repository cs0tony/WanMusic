// SPDX-License-Identifier: Apache-2.0
// Test-only stream descriptors. The driver owns both ends of the loopback fixture.
export function home() { return { title: "DL102", sections: [] }; }
export function lyrics() { return { lrc: "[00:01.00]Test line\n[00:02.00]Next line" }; }
export function stream({ id, quality }) {
    const m = /^(\d+):([a-z]+)$/.exec(id);
    if (!m || m[2] === "cached") throw Object.assign(new Error("Offline"), {code:"unsupported"});
    if ((m[2].startsWith("fallback") && quality === "lossless")
        || (m[2] === "fallbacklow" && quality === "high"))
        throw Object.assign(new Error("No lossless"), {code:"unavailable"});
    return { url: "http://127.0.0.1:" + m[1] + "/" + m[2] + "/" + quality + "?secret=demo",
        headers: { "X-Fixture": "private" }, quality: (["lower", "jump", "lowoffer"].includes(m[2]) || (m[2] === "mid" && quality === "lossless")) ? "standard" : quality,
        type: "wav" };
}
