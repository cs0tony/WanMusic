// SPDX-License-Identifier: Apache-2.0
// Read-only local source, deliberately delayed. No comment mutations or networking.
export function home() { return {title: "离线评论"}; }
const delay = ms => new Promise(resolve => setTimeout(resolve, ms));
const row = i => ({
  id: "reader-" + i, author: "听众 " + i,
  text: i === 1 ? "第 1 条留言，离线展示。🎧" :
        i === 2 ? "第一行🎵\n第二行\r\n第三行🎧\n第四行完整显示" :
        i === 3 ? "这是一段自动换行的评论。".repeat(7) + "末尾。" :
        "第 " + i + " 条留言，离线展示。",
  likes: i + 12, liked: i === 0,
  avatarUrl: "data:image/x-portable-pixmap,P3%0A1%201%0A255%0A55%20155%20140%0A",
  time: 1735689600000 + i * 1000,
});
let retry = true;
export async function comments({trackId, offset}) {
  await delay(trackId === "late" ? 450 : 110);
  if (trackId === "empty") return {comments: [], total: 0, more: false};
  if (trackId === "late") return {comments: [row(99)]};
  if (trackId === "unsupported")
    throw Object.assign(new Error("Unavailable"), {code: "unsupported"});
  if (trackId !== "abc_42_9") throw new Error("Wrong track");
  if (offset === 0) return {comments: Array.from({length: 7}, (_, i) => row(i)), total: 9, more: true};
  if (offset === 7 && retry) {
    retry = false;
    throw Object.assign(new Error("Retry the same page"), {code: "unavailable"});
  }
  if (offset === 7) return {comments: [row(6), row(7), row(7), row(8)], total: 9, more: false};
  throw new Error("Wrong offset");
}
