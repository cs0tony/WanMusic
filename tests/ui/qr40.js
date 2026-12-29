// SPDX-License-Identifier: Apache-2.0
// Offline-only. A cancelled login continuing to run would both modify storage
// and push a stale QR. The concurrent browse must survive every cancellation.
const delay = ms => new Promise(resolve => setTimeout(resolve, ms));
let attempts = 0;
export function home() {
  return { title: "QR40", sections: [{ title: "每日推荐", tracks: [{ id: "test", name: "离线" }] }] };
}
export function account() { return host.storage.get("user") || null; }
export async function browse({ page }) {
  if (page === "parallel") await delay(750);
  return { attempts, stale: !!host.storage.get("stale") };
}
export async function signIn() {
  const n = ++attempts;
  await delay(30);
  if (n === 5) {
    host.signInPrompt({ text: "准备登录" });
    await delay(350);
  }
  host.signInPrompt({ qr: "QR40-OFFLINE-" + n, text: "请用手机扫码登录" });
  if (n === 1) {
    await delay(200);
    host.signInPrompt({ text: "已扫码，请在手机上确认" });
  }
  await delay(n === 4 ? 300 : 1100);
  if (n === 4) throw new Error("二维码已过期");
  if (n < 4) {
    host.storage.set("stale", true);
    host.signInPrompt({ qr: "QR40-STALE", text: "旧请求" });
  }
  host.storage.set("user", { id: "test", name: "QR40-" + n });
  return account();
}
