export async function relay(args) {
  const p = await host.spawn(args.command, args.args);
  if (args.feed) p.write(args.feed);
  p.closeStdin();
  const line = await p.readLine();
  const code = await p.wait();
  return { line, code, errors: p.errorOutput() };
}
export async function run(args) {
  const p = await host.spawn(args.command, args.args);
  return { pid: p.pid };
}
