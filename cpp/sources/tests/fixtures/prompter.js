export async function signIn() {
  host.signInPrompt({ qr: "QRCODEDATA", text: "scan me" });
  await new Promise((r) => setTimeout(r, 80));
  return { id: "p", name: "Prompted", imageUrl: "" };
}
