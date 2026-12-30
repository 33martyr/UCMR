// The account form. Checking the fields, the encryption and the RPCN protocol are C++ (web/rpcn_client.cpp, built as
// rpcn.wasm); it runs in account-worker.js, so the page stays responsive. This file only shows what it says.
const CREATE = 1, SEND_TOKEN = 2;
const FIELDS = ['', '', 'name', 'password', 'confirm', 'email'];   // the numbers rpcn_field returns (1: the server)
const SERVER = '51.255.40.74';   // Reloaded's, the only one (u3mp/online-source/reloaded_server.h)
const $ = (id) => document.getElementById(id);
const form = $('form');
let relay = '', busy = false;

function say(text, kind = '') {
  $('says').textContent = text;
  $('says').dataset.kind = kind;
}
function mark(id, text) {
  $(id).setAttribute('aria-invalid', Boolean(text));
  $(`${id}-error`).textContent = text;
}
function clearMarks() { FIELDS.filter(Boolean).forEach((id) => mark(id, '')); }

function run(what) {
  if (busy) return;
  busy = true;
  clearMarks();
  $('fields').disabled = $('create').disabled = $('resend').disabled = true;
  say('Preparing your password', 'busy');
  const name = $('name').value.trim();
  const worker = new Worker('account-worker.js');
  const end = (ok, text, field) => {
    worker.terminate();
    busy = false;
    $('fields').disabled = $('create').disabled = $('resend').disabled = false;
    const id = FIELDS[field];
    if (id) {
      say('');
      mark(id, text);
      $(id).focus();
    } else {
      say(text, ok ? '' : 'error');
    }
    if (ok) {
      say('');
      for (const secret of ['password', 'confirm']) $(secret).value = '';
      $('done-title').textContent = what === CREATE ? 'Account created' : 'Token on its way';
      $('done-server').textContent = 'Reloaded';
      $('done-name').textContent = name;
      form.hidden = true;
      $('done').hidden = false;
      $('done').focus();
    }
  };
  worker.onmessage = ({ data }) => (data.progress ? say(data.progress, 'busy') : end(data.ok, data.text, data.field));
  worker.onerror = () => end(false, 'This browser could not start the sign-up. Update it, or create the account in the launcher.', 0);
  worker.postMessage({ relay, what, fields: [SERVER, name, $('password').value, $('confirm').value, $('email').value.trim()] });
}

form.addEventListener('submit', (event) => { event.preventDefault(); run(CREATE); });
$('resend').addEventListener('click', () => run(SEND_TOKEN));
$('again').addEventListener('click', () => { form.reset(); say(''); $('done').hidden = true; form.hidden = false; $('name').focus(); });

// relay.json names the relay (web/README.md). Without one the page points to the launcher.
fetch('relay.json').then((answer) => answer.json()).then((config) => { relay = config.relay || ''; }).catch(() => {}).finally(() => {
  form.hidden = !relay;
  $('offline').hidden = Boolean(relay);
  $('private').hidden = !relay;
  if (relay) {   // wakes a sleeping relay while the visitor fills in the form
    const knock = new WebSocket(relay);
    knock.onopen = () => knock.close();
  }
});
