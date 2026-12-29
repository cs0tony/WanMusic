// SPDX-License-Identifier: Apache-2.0
// No network or media. Exercise actual source RPC and a real queue cursor.
const rows = (prefix, n, offset = 0) => Array.from({ length: n }, (_, i) => ({
  id: prefix + (offset + i), name: "试音 " + (offset + i + 1),
  artists: [{ name: "白昼" }], album: { name: "时光电台" }, duration: 181000,
}));
const links = [
  { title: "排行榜", page: "charts" }, { title: "私人 FM", page: "fm" },
  { title: "发现音乐", page: "discover" }, { title: "有声书", page: "audiobooks" },
];
const book = {
  id: "book", name: "山间来信", publisher: "朗读工作室", episodeCount: 211,
  description: "第一封信来自风雪中的灯塔，讲述守塔人如何在漫长的冬夜里收集远方的问候。\n".repeat(5) + "简介末尾。",
};
const episodes = (prefix, n, offset) => rows(prefix, n, offset).map((t, i) => ({
  ...t,
  artists: [{ name: i + offset === 31 ? "特邀嘉宾" : book.publisher }],
  published: i === 1 ? undefined : i === 2 ? "0000-00-00" : "2024-02-29",
}));
const offsets = [];
const pageCalls = [];
const liked = new Set();
let guestHeartRequests = 0;
export function like({ id, on }) {
  if (!account()) ++guestHeartRequests;
  if (on) liked.add(id);
  else liked.delete(id);
}
export function isLiked({ ids }) {
  if (!account()) ++guestHeartRequests;
  return Object.fromEntries(ids.map(id => [id, liked.has(id)]));
}
export function account() { return host.storage.get("br59") || null; }
export function signIn() {
  host.storage.set("br59", { id: "fixture", name: "离线测试" });
  return account();
}
export function signOut() { host.storage.remove("br59"); }
export function home() {
  return { title: "BR59 首页", sections: [
    { title: "每日推荐", morePage: "daily", tracks: rows("daily", 10) },
    { title: "发现", links },
  ] };
}
export function browse({ page }) {
  switch (page) {
    case "daily": return { title: "每日推荐", sections: [{ tracks: rows("daily", 30) }] };
    case "discover": return { title: "发现音乐", sections: [
      { links: [{title: "全部歌手", page: "singers:0:0"}] },
      { title: "AI 推荐", tracks: rows("ai", 10), morePage: "ai" },
    ] };
    case "singers:0:0":
    case "singers:0:1": return { title: "歌手", sections: [
      { links: ["全部", "男歌手", "女歌手", "组合"].map((title, i) =>
          ({title, page: "singers:0:" + i})).filter(link => link.page !== page) },
      { title: "热门", artists: [{id: "x", name: "林夏"}, {id: "y", name: "白昼"}] },
    ] };
    case "ai": return { title: "AI 推荐", sections: [
      { title: "类似最近播放", tracks: rows("similar", 7) },
      { title: "AI 推荐", tracks: rows("ai", 30) },
    ] };
    case "charts": return { title: "排行榜", sections: [{ links: [{ title: "热歌榜", page: "rank:7" }] }] };
    case "rank:7": return { title: "热歌榜", sections: [{ tracks: rows("rank", 100) }] };
    case "audiobooks": return { title: "有声书", sections: [{ shows: [book] }] };
    case "heartRequests": return { title: String(guestHeartRequests) };
    case "offsets": return { title: offsets.join(",") };
    case "pageCalls": return { title: pageCalls.join(",") };
  }
}
export async function show({ id, offset }) {
  if (id !== "book" && id !== "plain") pageCalls.push(id + offset);
  if (id === "tiny") {
    const n = offset === 3 ? 2 : 3;
    return { show: { id, episodeCount: 8 }, episodes: rows(id, n, offset), more: offset + n < 8 };
  }
  if (id === "cursor") {
    // One episode overlaps across pages. A valid cursor wins over the size,
    // a stale cursor falls back to the size, then to the raw response length.
    const start = { 0: 0, 7: 1, 11: 3, 13: 5 }[offset];
    if (start == null) throw new Error("Wrong explicit offset");
    return { show: { id }, episodes: rows(id, 2, start), more: offset < 13,
      nextOffset: offset < 11 ? 7 : -1, pageSize: offset < 11 ? 4 : 1 };
  }
  if (id === "repeat") {
    const episodes = rows(id, 16);
    episodes[0].name += " " + offset; // Volatile metadata, stable identity.
    return { show: { id }, episodes, more: true };
  }
  if (id === "empty") return { show: { id }, episodes: rows(id, offset ? 0 : 2), more: true };
  if (id === "serial") {
    const page = Math.floor(offset / 30);
    const counts = [27, 28, 30, 7];
    const start = counts.slice(0, page).reduce((a, b) => a + b, 0);
    return { show: { id, episodeCount: 97 }, episodes: rows(id, counts[page], start), more: page < 3 };
  }
  if (id === "compact") {
    const page = Math.floor(offset / 5);
    return { show: { id }, episodes: rows(id, 4, page * 4), more: page < 2 };
  }
  if (id === "filtered") {
    // A page-indexed source skips episodes without a hash. Show
    // metadata may also be absent on a successful first episode response.
    const page = Math.floor(offset / 30);
    const part = episodes("part", page ? 6 : 30, page * 30).filter(t => t.id !== "part17");
    return { show: { ...book, id, publisher: "", episodeCount: 36, description: page ? book.description : "" },
      episodes: part, more: page === 0 };
  }
  if (id === "plain") return {
    show: { id, name: "短简介", description: "无作者和日期。", episodeCount: 2 },
    episodes: rows("plain", 2).map(t => ({ ...t, artists: [] })), more: false,
  };
  if (id !== "book" || offset == null) throw new Error("Invalid show arguments");
  offsets.push(offset);
  await new Promise(resolve => setTimeout(resolve, 90));
  if (offset === 30 && offsets.length === 2) throw new Error("测试翻页失败");
  const n = Math.min(30, book.episodeCount - offset);
  return { show: book, episodes: episodes("book", n, offset), more: offset + n < book.episodeCount };
}
export function stream() { throw Object.assign(new Error("Silent test"), { code: "unsupported" }); }
