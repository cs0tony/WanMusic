// A sign-in that never comes back on its own: only the host's cancel frame
// (SourceSession::abortSignIn) can end it, so the abort test has a target.
// The prompt says the host has taken the request in; the abort may go out.
export async function signIn() {
  host.signInPrompt({ text: "hanging" });
  await new Promise(() => {});
}
export function account() { return null; }
