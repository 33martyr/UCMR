// Every page: the menu on small screens. The start page: the download for this system and the guide's progress.
const menu = document.getElementById('menu');
const menuButton = document.querySelector('.menu-button');
function showMenu(open) {
  menu.classList.toggle('is-open', open);
  menuButton.setAttribute('aria-expanded', open);
}
menuButton.addEventListener('click', () => showMenu(!menu.classList.contains('is-open')));
menu.addEventListener('click', () => showMenu(false));
document.addEventListener('keydown', (event) => {
  if (event.key === 'Escape' && menu.classList.contains('is-open')) { showMenu(false); menuButton.focus(); }
});

const download = document.getElementById('download-yours');
if (download) {
  const agent = navigator.userAgent;
  const phone = /Android|iPhone|iPad/.test(agent) || (/Mac/.test(agent) && navigator.maxTouchPoints > 1);
  const system = phone ? '' : /Windows/.test(agent) ? 'windows' : /Mac/.test(agent) ? 'macos' : /Linux/.test(agent) ? 'linux' : '';
  const row = system && document.querySelector(`[data-system="${system}"]`);
  if (row) {
    row.classList.add('is-yours');
    download.textContent = `Download for ${row.querySelector('h3').textContent}`;
    // A browser does not say which processor a Mac has: that button leads to the list. On the others x64 is the usual one.
    if (system !== 'macos') download.href = row.querySelector('a').href;
  }
}

const boxes = [...document.querySelectorAll('[data-completes]')];
if (boxes.length) {
  const key = 'uncharted-multiplayer-guide';
  try {
    const saved = JSON.parse(localStorage.getItem(key));
    if (Array.isArray(saved)) boxes.forEach((box, i) => { box.checked = Boolean(saved[i]); });
  } catch { /* first visit, or no storage */ }
  const show = () => {
    const done = boxes.filter((box) => box.checked).length;
    const next = boxes.find((box) => !box.checked);
    for (const box of boxes) {
      const stop = document.querySelector(`[data-step="${box.dataset.completes}"]`);
      stop.classList.toggle('is-done', box.checked);
      stop.classList.toggle('is-next', box === next);
    }
    document.querySelectorAll('[data-progress]').forEach((p) => { p.textContent = `${done} of ${boxes.length} done`; });
    const bar = document.querySelector('.next');
    bar.style.setProperty('--done', done);
    bar.querySelector('a').href = next ? `#${next.dataset.completes}` : 'account.html';
    bar.querySelector('[data-next]').textContent = next
      ? `Next: ${document.querySelector(`[data-step="${next.dataset.completes}"]`).textContent}` : 'All set. Have fun!';
  };
  boxes.forEach((box) => box.addEventListener('change', () => {
    show();
    try { localStorage.setItem(key, JSON.stringify(boxes.map((b) => b.checked))); } catch { /* no storage */ }
  }));
  show();
}
