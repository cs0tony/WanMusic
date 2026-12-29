export function echo(x) { return x; }
export function nothing() {}
export async function slow({ ms }) { await new Promise((r) => setTimeout(r, ms)); return "woke"; }
export function throwSignIn() { throw Object.assign(new Error("sign in first"), { code: "signIn" }); }
export function throwSetup() { throw Object.assign(new Error("needs setting"), { code: "setup" }); }
export function throwUnavailable() { throw Object.assign(new Error("gone"), { code: "unavailable" }); }
export function throwUnsupported() { throw Object.assign(new Error("no"), { code: "unsupported" }); }
export function throwPlain() { throw new Error("plain words"); }
