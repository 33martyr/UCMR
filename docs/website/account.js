// The account form. Checking the fields, the encryption and the RPCN protocol are C++ (web/rpcn_client.cpp, built as
// rpcn.wasm); it runs in account-worker.js, so the page stays responsive. This file only shows what it says.
const CHECK = 0, CREATE = 1, SEND_TOKEN = 2;
const FIELDS = ['', 'server', 'name', 'password', 'confirm', 'email'];   // the numbers rpcn_field returns
const OFFICIAL = 'np.rpcs3.net';
const $ = (id) => document.getElementById(id);
const form = $('form');
let relay = '', busy = false;

const isOther = () => form.elements.where.value === 'other';
function say(text, kind = '') {
  $('says').textContent = text;
  $('says').dataset.kind = kind;
}
function mark(id, text) {
  $(id).setAttribute('aria-invalid', Boolean(text));
  $(`${id}-error`).textContent = text;
}
function clearMarks() { FIELDS.slice(1).forEach((id) => mark(id, '')); }

function run(what) {
  if (busy) return;
  busy = true;
  clearMarks();
  $('fields').disabled = $('create').disabled = $('resend').disabled = true;
  say(what === CHECK ? 'Checking the server' : 'Preparing your password', 'busy');
  const server = isOther() ? $('server').value.trim() : OFFICIAL;
  const name = $('name').value.trim();
  const worker = new Worker('account-worker.js');
  const end = (ok, text, field) => {
    worker.terminate();
    busy = false;
    $('fields').disabled = $('create').disabled = $('resend').disabled = false;
    const id = what === CHECK && !ok ? 'server' : FIELDS[field];
    if (ok && what === CHECK) {   // the answer stands under the address it is about
      say('');
      $('server-hint').textContent = text;
    } else if (id && !(id === 'server' && !isOther())) {
      say('');
      mark(id, text);
      $(id).focus();
    } else {
      say(text, ok ? '' : 'error');
    }
    if (ok && what !== CHECK) {
      say('');
      for (const secret of ['password', 'confirm']) $(secret).value = '';
      $('done-title').textContent = what === CREATE ? 'Account created' : 'Token on its way';
      $('done-server').textContent = server;
      $('done-name').textContent = name;
      $('done-add').hidden = !isOther();
      form.hidden = true;
      $('done').hidden = false;
      $('done').focus();
    }
  };
  worker.onmessage = ({ data }) => (data.progress ? say(data.progress, 'busy') : end(data.ok, data.text, data.field));
  worker.onerror = () => end(false, 'This browser could not start the sign-up. Update it, or create the account in the launcher.', 0);
  worker.postMessage({ relay, what, fields: [server, name, $('password').value, $('confirm').value, $('email').value.trim()] });
}

form.addEventListener('submit', (event) => { event.preventDefault(); run(CREATE); });
$('resend').addEventListener('click', () => run(SEND_TOKEN));
$('check').addEventListener('click', () => run(CHECK));
$('server').addEventListener('keydown', (event) => { if (event.key === 'Enter') { event.preventDefault(); run(CHECK); } });
$('again').addEventListener('click', () => { form.reset(); showServer(); $('done').hidden = true; form.hidden = false; $('name').focus(); });
const serverHint = $('server-hint').textContent;
$('server').addEventListener('input', () => { $('server-hint').textContent = serverHint; mark('server', ''); });
function showServer() { $('other-server').hidden = !isOther(); say(''); }
form.addEventListener('change', (event) => { if (event.target.name === 'where') showServer(); });

// relay.json names the relay (web/README.md). Without one the page points to the launcher.
fetch('relay.json').then((answer) => answer.json()).then((config) => { relay = config.relay || ''; }).catch(() => {}).finally(() => {
  form.hidden = !relay;
  $('offline').hidden = Boolean(relay);
  $('private').hidden = !relay;
  showServer();
  if (relay) {   // wakes a sleeping relay while the visitor fills in the form
    const knock = new WebSocket(relay);
    knock.onopen = () => knock.close();
  }
});
