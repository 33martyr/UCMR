// Carries bytes between rpcn.wasm and the relay. See web/rpcn_client.cpp for the calls.
const TIME_LIMIT = 40000, WAKE_LIMIT = 120000, RETRY = 3000;

// A free host puts the relay to sleep when nobody uses it, and takes about a minute to wake it up again. It may refuse
// connections until then, so this goes on trying. Resolves to an open socket, or null.
async function connect(relay) {
  const start = Date.now();
  const notice = setTimeout(() => postMessage({ progress: 'Waking up the sign-up service. This can take a minute' }), 4000);
  while (Date.now() - start < WAKE_LIMIT) {
    const socket = new WebSocket(relay);
    socket.binaryType = 'arraybuffer';
    const open = await new Promise((resolve) => {
      const limit = setTimeout(() => resolve(false), WAKE_LIMIT - (Date.now() - start));
      socket.onopen = () => { clearTimeout(limit); resolve(true); };
      socket.onclose = () => { clearTimeout(limit); resolve(false); };
    });
    if (open) { clearTimeout(notice); return socket; }
    socket.onclose = null;
    socket.close();
    await new Promise((resolve) => { setTimeout(resolve, RETRY); });
  }
  clearTimeout(notice);
  return null;
}

onmessage = async ({ data: { relay, what, fields } }) => {
  let memory;
  const { instance } = await WebAssembly.instantiate(await (await fetch('rpcn.wasm')).arrayBuffer(), {
    env: { random: (at, size) => { crypto.getRandomValues(new Uint8Array(memory.buffer, at, size)); } },
  });
  const rpcn = instance.exports;
  memory = rpcn.memory;
  const text = (at) => {
    const bytes = new Uint8Array(memory.buffer, at);
    return new TextDecoder().decode(bytes.subarray(0, bytes.indexOf(0)));
  };
  let ended = false;
  const report = (ok, message, field = 0) => { if (!ended) { ended = true; postMessage({ ok, text: message, field }); } };
  const result = () => report(rpcn.rpcn_state() === 1, text(rpcn.rpcn_message()), rpcn.rpcn_field());

  const input = new TextEncoder().encode(fields.map((f) => `${f.replaceAll('\0', '')}\0`).join(''));
  const fits = input.length <= rpcn.rpcn_input_size();
  if (fits) new Uint8Array(memory.buffer, rpcn.rpcn_input(), input.length).set(input);
  if (!rpcn.rpcn_begin(what, fits ? input.length : 0) || !rpcn.rpcn_prepare()) return result();

  postMessage({ progress: 'Connecting to the server' });
  const unreachable = 'The sign-up service cannot be reached. Try again later, or create the account in the launcher.';
  const socket = await connect(relay);
  if (!socket) return report(false, unreachable);
  postMessage({ progress: 'Connecting to the server' });
  let linked = false;
  const send = () => {
    for (let n; (n = rpcn.rpcn_take()) > 0;) socket.send(new Uint8Array(memory.buffer, rpcn.rpcn_net(), n).slice());
  };
  const lost = () => {
    if (!linked) return report(false, unreachable);
    rpcn.rpcn_closed();
    result();
  };
  socket.onclose = lost;
  socket.onmessage = ({ data }) => {
    if (typeof data === 'string') {
      if (data !== 'ok') return report(false, data);
      linked = true;
      if (what) postMessage({ progress: what === 1 ? 'Creating your account' : 'Asking for your token' });
      return send();
    }
    for (let at = 0; at < data.byteLength && rpcn.rpcn_state() === 0; at += rpcn.rpcn_net_size()) {
      const part = new Uint8Array(data, at, Math.min(rpcn.rpcn_net_size(), data.byteLength - at));
      new Uint8Array(memory.buffer, rpcn.rpcn_net(), part.length).set(part);
      rpcn.rpcn_feed(part.length);
    }
    send();
    if (rpcn.rpcn_state() !== 0) { socket.onclose = null; socket.close(); result(); }
  };
  socket.send(text(rpcn.rpcn_target()));
  setTimeout(lost, TIME_LIMIT);
};
