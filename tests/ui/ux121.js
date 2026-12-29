// SPDX-License-Identifier: Apache-2.0
// Offline discovery → playlist fixture. No network, account or playable media.
const tracks = ["雨夜", "山间", "晨光", "山间"].map(name => ({
  id: name, name, artists: [{ name: "白昼" }], album: { name: "归途" }, duration: 153000,
}));
const card = { id: "ux121", name: "风景在路上", trackCount: tracks.length };
export function home() { return { title: "首页" }; }
export function browse() {
  return { title: "发现", sections: [{ playlists: [card] }, { tracks }] };
}
export function playlist() { return { ...card, tracks }; }
export function isLiked({ ids }) { return Object.fromEntries(ids.map(id => [id, false])); }
