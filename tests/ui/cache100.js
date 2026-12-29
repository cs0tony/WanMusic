// SPDX-License-Identifier: Apache-2.0
// The test driver owns the loopback server and generates a silent WAV.
let calls = 0;
export function home() { return { title: "CACHE100", sections: [] }; }
export function browse() { return { calls }; }
export function stream({ id }) {
  ++calls;
  const m = /^cache100:(\d+):(\d+):%1\/测试$/.exec(id);
  if (calls !== 1 || !m)
    throw Object.assign(new Error("Offline"), { code: "unsupported" });
  return { url: "http://127.0.0.1:" + m[1] + "/signed?token=secret",
    headers: { "X-Test": "private" }, size: Number(m[2]),
    quality: "high", type: "wav", gain: -3, peak: .8 };
}
