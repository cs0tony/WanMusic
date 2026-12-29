// SPDX-License-Identifier: Apache-2.0
// Local palette tiles only. No playback, network, or account.
const colors = ["226 83 60", "50 143 173", "253 175 77", "90 79 180", "48 157 110", "209 81 132"];
const names = ["浅海潮汐", "山路回声", "落日列车", "午夜天幕", "春日漫步", "旧城灯火"];
export function home() {
  const links = Array.from({length: 30}, (_, i) => ({
    page: "tile" + i, title: names[i % names.length], subtitle: "离线样本 " + (i + 1),
    imageUrl: "data:image/x-portable-pixmap," +
      encodeURIComponent("P3\n4 4\n255\n" + (colors[i % colors.length] + "\n").repeat(16)),
  }));
  return { title: "首页", sections: [{ title: "发现", links }] };
}
export function account() { return null; }
export function browse() { return {}; }
