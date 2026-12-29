export function remoteState() { return { playing: true, trackId: "t1", position: 1000,
                                         duration: 120000, volume: 40, device: "room" }; }
export function remoteDevices() { return [{ id: "room", name: "Living room", active: true }]; }
export function remotePlay(a) { return a.ids.length; }
export function remotePause() { return true; }
export function remoteResume() { return "playing"; }
export function remoteSeek(a) { return a.position; }
export function remoteVolume(a) { return a.percent; }
export function remoteUse(a) { return a.device; }
export function lyrics(a) { return { lines: [
    { start: 500, end: 2500, text: "hello", translation: "嗨",
      words: [{ start: 500, end: 1500, text: "he" }, { start: 1500, end: 2500, text: "llo" }] },
    { start: 3000, text: "world" }] }; }
