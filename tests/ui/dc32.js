// SPDX-License-Identifier: Apache-2.0
// Exercise the actual sidebar and browse routes without remote images or audio.
const rows = (id, n) => Array.from({ length: n }, (_, i) => ({
  id: id + i, name: "曲目 " + (i + 1), artists: [{ name: "白昼" }],
}));
const art = i => "data:image/x-portable-pixmap," + encodeURIComponent(
  "P3\n4 4\n255\n" + (["220 80 110\n", "55 145 155\n", "60 107 207\n"][i % 3]).repeat(16));
export function home() { return { title: "DC32" }; }
export function browse({ page }) {
  if (page === "discover") return { title: "发现音乐", sections: [
    { title: "AI 推荐", morePage: "ai", tracks: rows("ai", 10) },
    { title: "场景音乐", links: [
      { page: "scene:1", title: "专注", subtitle: "学习与工作" },
      { page: "scene:2", title: "午后小憩", imageUrl: art(1) },
    ] },
    { title: "主题歌单", links: [
      { page: "theme:1", title: "晴天的海边，一起去看日落", subtitle: "海风与吉他" },
    ] },
    { title: "歌手", links: [
      { page: "singers:7:0", title: "粤语" }, { page: "singers:0m:0", title: "独立音乐人" },
    ] },
    { links: [{ page: "hot", title: "热门搜索", subtitle: "大家都在搜" }] },
    { title: "发现", links: [{ page: "custom", title: "更多音乐" }] },
  ] };
  if (page === "charts") return { title: "排行榜", sections: [{
    links: Array.from({ length: 13 }, (_, i) => ({
      title: "榜单 " + (i + 1), subtitle: "每日更新", page: "rank:" + i,
      imageUrl: i === 3 ? undefined : art(i),
    })),
  }] };
  return { title: page, sections: [{ tracks: rows(page + "-", 7) }] };
}
export function stream() { throw Object.assign(new Error("Silent test"), { code: "unsupported" }); }
