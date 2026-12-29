export async function signIn() {
  const { cookie } = await host.webSignIn({ url: "https://signin.example/in",
                                            cookiesOf: "https://signin.example/in", until: ["sid"] });
  return { id: "w", name: "Cookie:" + cookie.slice(0, 12), imageUrl: "" };
}
