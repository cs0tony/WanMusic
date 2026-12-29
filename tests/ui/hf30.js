// SPDX-License-Identifier: Apache-2.0
// Isolated source for WANMUSIC_HF30_DRIVER. No network, credentials or audio.
const colors = ["240 65 60", "55 215 115", "52 110 240"];
// 首张封面上下不对称，旋转后可在露出的圆标上测到真实颜色变化。
const pixels = (prefix, i) => prefix === "home" && i === 0
  ? ("240 10 30\n".repeat(8) + "240 100 70\n".repeat(8))
  : (colors[i % 3] + "\n").repeat(16);
const rows = (prefix, count) => Array.from({ length: count }, (_, i) => ({
  id: prefix + i, name: "推荐曲目 " + (i + 1),
  artists: prefix === "home" && i === 1 ? [{ name: "微光" }, { name: "南岸" }]
    : [{ name: ["北岸", "微光", "长风"][i % 3] }],
  album: { imageUrl: "data:image/x-portable-pixmap," +
    encodeURIComponent("P3\n4 4\n255\n" + pixels(prefix, i)) },
}));
export function home() {
  return { title: "HF30 · 首页", sections: [
    { title: "每日推荐", morePage: "daily", tracks: rows("home", 3) },
    { title: "新歌速递", tracks: rows("new", 4) },
  ] };
}
export function browse({ page }) {
  if (page === "daily") return { title: "每日推荐", sections: [{ tracks: rows("daily", 13) }] };
  return {};
}
export function account() { return host.storage.get("hf30") || null; }
export async function signIn() {
  host.signInPrompt({ text: "HF30" });
  // Leave the prompt open for the login-dialog probe as well.
  await new Promise(resolve => setTimeout(resolve, 4600));
  host.storage.set("hf30", { id: "fixture", name: "离线测试" });
  return account();
}
export function signOut() { host.storage.remove("hf30"); }
export function stream() { throw Object.assign(new Error("Silent test"), { code: "unsupported" }); }
