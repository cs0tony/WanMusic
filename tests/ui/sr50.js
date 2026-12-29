// SPDX-License-Identifier: Apache-2.0
// Search and content panel fixture. No network, credentials or playable media.
const wait = ms => new Promise(resolve => setTimeout(resolve, ms));
const long = "雨后草地上的风和远处的列车 · 一段足够长的离线测试标题".repeat(2);
const track = (id, name) => ({
  id, name, duration: 185000, artists: [{ id: "singer", name: "林青" }],
  album: { id: "album", name: "夜航" }
});
const rows = [track("test", long), track("other", "旅途")];
export function home() { return { title: "SR50", sections: [{ tracks: rows }] }; }
export function isLiked({ ids }) { return { [ids[0]]: false }; }
export function browse() { return { title: "发现", sections: [{ tracks: rows }] }; }
export function stream() { throw Object.assign(new Error("Silent test"), { code: "unsupported" }); }
function detail({ id }) { return { title: "详情", tracks: [track(id, "详情曲目")] }; }
export function artist(args) { return detail(args); }
export function album(args) { return detail(args); }
export function playlist(args) { return detail(args); }
export function show(args) { return detail(args); }

let attempts = 0, repeated = 0, pageAttempts = 0;
export async function search({ query, kind, offset }) {
  const n = query === "repeat" ? ++repeated : 0;
  await wait(query === "old" || n === 1 || (query === "switch" && kind === "tracks")
    || (query === "escape" && offset) ? 600 : 80);
  if ((query === "error" && !attempts++) || (query === "retry" && offset && !pageAttempts++))
    throw Object.assign(new Error("Fixture failed"), { code: "unavailable" });
  if (query === "full") return { tracks: Array.from({ length: 20 }, (_, i) => track(String(i), query)) };
  if (query === "empty" || (query === "blank" && offset))
    return { [kind]: [], more: true };
  const paged = ["夜航", "retry", "blank", "escape"].includes(query);
  const count = paged ? (offset ? 2 : 17) : 3;
  const names = { artists: "歌手", albums: "专辑", playlists: "歌单", shows: "播客" };
  return {
    [kind]: Array.from({ length: count }, (_, i) => {
      const id = [query, kind, offset, i, n].join("/");
      if (kind === "tracks") return track(id, query === "林青岚" && i === 0
        ? long : query + " · " + (offset + i + 1));
      return { id, name: names[kind] + " · " + (offset + i + 1),
        artists: [{ name: "林青" }], trackCount: 8, publisher: "远方电台" };
    }),
    more: paged && offset === 0
  };
}

// A slow result must not replace a newer query or cross into the local library.
let slowRequestStarted = false, signInRejected = false;
export async function suggest({ query }) {
  if (query === "旧词") slowRequestStarted = true;
  await wait(query === "旧词" || query === "切换" ? 950 : 45);
  if (query === "夜航") return ["夜航星", "夜航员"];
  if (query === "新词" && !slowRequestStarted) return ["未发出旧请求"];
  if (query === "登录失效") {
    signInRejected = true;
    throw Object.assign(new Error("需要登录"), { code: "signIn" });
  }
  if (query === "重试联想") return [signInRejected ? "重试成功" : "未触发登录失效"];
  if (query === "多条") return Array.from({ length: 14 }, (_, i) => query + (i + 1));
  return [query + "推荐", query + "延伸"];
}
