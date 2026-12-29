// SPDX-License-Identifier: Apache-2.0
// Isolated LD31 source. Only local timers and synthetic rows.
const delay = ms => new Promise(resolve => setTimeout(resolve, ms));
const tracks = [{ id: "ld31", name: "离线曲目", artists: [{ name: "测试" }] }];
export async function home() {
  await delay(650);
  return { title: "LD31", sections: [{ tracks, morePage: "daily" }] };
}
export async function browse({ page }) {
  if (page !== "quick") await delay(page === "discover" ? 1700 : 650);
  if (page === "error") throw Object.assign(new Error("LD31 failed"), { code: "unavailable" });
  return { title: page, sections: [{ tracks }] };
}
export async function search({ query }) {
  await delay(query === "old" ? 1350 : 550);
  return { tracks };
}
export async function playlist() { await delay(600); return { tracks }; }
export async function album() { await delay(600); return { title: "album", sections: [{ tracks }] }; }
export async function liked() { await delay(600); return tracks; }
export async function playlists() { await delay(600); return []; }
export function account() { return { id: "fixture", name: "离线账号" }; }
export function stream() { throw Object.assign(new Error("Silent test"), { code: "unsupported" }); }
