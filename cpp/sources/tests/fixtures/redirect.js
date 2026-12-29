export async function signIn() {
  const q = await host.waitForRedirect({ port: @PORT@, path: "/cb", timeout: 8000 });
  return { id: "cb:" + q.token, name: "Redirected", imageUrl: "" };
}
