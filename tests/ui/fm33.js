// SPDX-License-Identifier: Apache-2.0
// No network, credentials or audio. The simulated device only reports state.
const delay = ms => new Promise(resolve => setTimeout(resolve, ms));
const fail = message => { throw Object.assign(new Error(message), { code: "unavailable" }); };
const art = i => "data:image/x-portable-pixmap," + encodeURIComponent("P3\n4 4\n255\n" +
  (["182 47 76\n", "26 155 141\n", "40 105 186\n"][i % 3]).repeat(16));
let lists = 0, small = 0, normal = 0, liked = {}, state = {};
const modes = [
  { id: "normal", name: "私人FM", description: "根据你的口味，一直播下去" },
  { id: "small", name: "小众FM", description: "少有人知的好歌" },
];
export function home() { return { title: "FM33" }; }
export function account() { return { id: "listener", name: "离线听众" }; }
export function signIn() { fail("Unexpected sign-in"); }
export function browse() { return { title: "私人FM", sections: [{ stations: modes }] }; }
export async function stations() {
  ++lists;
  await delay(180);
  if (lists === 1) fail("电台暂时离线");
  if (lists === 2) return [];
  if (lists === 5) throw Object.assign(new Error("Use browse"), { code: "unsupported" });
  if (lists === 4) return modes.concat(["晴天", "夜行", "雨声"].map((name, i) => ({
    id: "other" + i, name, imageUrl: art(i),
  })));
  return modes;
}
export async function stationNext({ id }) {
  await delay(180);
  if (id === "normal" && ++normal === 1) fail("稍后再来");
  if (id === "small" && ++small === 1) return [{ id: "blocked", unavailable: true }];
  const prefix = id + (id === "small" ? small : normal);
  return [{ id: "blocked", unavailable: true }, ...["沿海公路", "海岸线", "星夜"].map((name, i) => ({
    id: prefix + "-" + i, name, artists: [{ id: "shore", name: "白昼" }, { name: "微光" }],
    album: { imageUrl: art(i) },
  }))];
}
export function like({ id, on }) {
  if (id.endsWith("-1")) fail("喜欢失败");
  liked[id] = on;
}
export function isLiked({ ids }) { return Object.fromEntries(ids.map(id => [id, !!liked[id]])); }
export function remotePlay({ ids }) {
  if (ids[0] === "other02-0")
    throw Object.assign(new Error("设备未就绪"), { code: "unsupported" });
  state = { trackId: ids[0], playing: true, position: 0, duration: 180000 };
}
export function remoteState() { return state; }
export function remoteDevices() { return []; }
export function remotePause() { state.playing = false; }
export function remoteResume() { state.playing = true; }
export function signOut() {}
export function artist({ id }) { return { name: id === "shore" ? "白昼" : "" }; }
export function search() { return { tracks: [] }; }
