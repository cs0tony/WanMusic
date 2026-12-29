// SPDX-License-Identifier: Apache-2.0
// Isolated plugin. All counters are in the plugin host, not in the UI.
const counts = {};
const hit = key => counts[key] = (counts[key] || 0) + 1;
const wait = ms => new Promise(resolve => setTimeout(resolve, ms));
const tracks = (prefix, n) => Array.from({ length: n }, (_, i) => ({
  id: prefix + i, name: "试音 " + (i + 1), artists: [{ name: "明月" }],
}));
const links = Array.from({ length: 24 }, (_, i) => ({
  title: "精选 " + (i + 1), page: "rank:" + i, subtitle: "今日更新",
}));
export function account() { return host.storage.get("tc44") || null; }
export function signIn() {
  host.storage.set("tc44", { id: "user", name: "离线听众" });
  return account();
}
export function signOut() { host.storage.remove("tc44"); }
export async function home() {
  const n = hit("home");
  await wait(180);
  if (n === 3) throw Object.assign(new Error("暂时离线"), { code: "unavailable" });
  if (n === 4) return { title: "TC44 空首页", sections: [] };
  return { title: "TC44 首页 " + n, sections: [
    { title: "每日推荐", tracks: tracks("home", 3), morePage: "daily" },
    { title: "新歌", tracks: tracks("new", 10) },
    { title: "热歌", tracks: tracks("hot", 10) },
  ] };
}
export async function browse({ page }) {
  if (page === "__counts") return { counts };
  const n = hit(page);
  const who = account() ? "登录" : "游客";
  if (page === "retry" && n === 1)
    throw Object.assign(new Error("测试失败"), { code: "unavailable" });
  if (page === "slow" || page === "auth" || page === "source") await wait(n === 1 ? 850 : 100);
  if (page === "discover" || page === "charts") await wait(280);
  const name = { discover: "发现音乐", charts: "排行榜" }[page] || page;
  const title = name + " " + n + " " + who;
  if (page === "following") return { title, sections: [{ artists: [{id: "m", name: "明月"}] }] };
  return { title, sections: page === "discover" || page === "charts" ? [{ links }] : [] };
}
export function stations() {
  hit("stations");
  return [{ id: "normal", name: "私人FM" }, { id: "small", name: "小众FM" }];
}
export function stationNext() { return []; }
export async function liked({ offset }) {
  const n = hit("liked" + offset);
  await wait(150);
  return { tracks: tracks("liked" + offset + "-" + n + "-", offset ? 2 : 20), more: !offset };
}
export function like() {}
export function playlists() { hit("playlists"); return [{ id: "1", name: "我的歌单", mine: true }]; }
