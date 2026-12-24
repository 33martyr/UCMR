// The menu on small screens, the download for this system, and the guide, one step at a time.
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

const agent = navigator.userAgent;
const phone = /Android|iPhone|iPad/.test(agent) || (/Mac/.test(agent) && navigator.maxTouchPoints > 1);
const system = phone ? '' : /Windows/.test(agent) ? 'windows' : /Mac/.test(agent) ? 'macos' : /Linux/.test(agent) ? 'linux' : '';
if (system) document.querySelector(`[data-system="${system}"]`)?.classList.add('is-yours');

const download = document.getElementById('download-yours');
if (download) {
  if (system) download.textContent = `Download for ${{ windows: 'Windows', macos: 'macOS', linux: 'Linux' }[system]}`;
  // A browser does not say which processor a Mac has: that button leads to the list. On the others x64 is the usual one.
  download.href = download.dataset[system] || download.href;
  // Links to the sections this page had before each got its own page.
  const moved = { download: 'download.html', crossplay: 'crossplay.html', guide: 'guide.html' };
  for (const step of ['game', 'data', 'eboot', 'import', 'account']) moved[step] = `guide.html#${step}`;
  const target = moved[location.hash.slice(1)];
  if (target) location.replace(target);
}

const boxes = [...document.querySelectorAll('[data-completes]')];
if (boxes.length) {
  const key = 'uncharted-multiplayer-guide';
  try {
    const saved = JSON.parse(localStorage.getItem(key));
    if (Array.isArray(saved)) boxes.forEach((box, i) => { box.checked = Boolean(saved[i]); });
  } catch { /* first visit, or no storage */ }

  const guide = document.getElementById('guide');
  const names = boxes.map((box) => box.dataset.completes);
  const steps = names.map((name) => document.getElementById(name));
  const stops = names.map((name) => document.querySelector(`[data-step="${name}"]`));
  const back = document.getElementById('back'), next = document.getElementById('next');
  guide.classList.add('is-paged');
  document.querySelector('.turn').hidden = false;

  const progress = () => {
    boxes.forEach((box, i) => stops[i].classList.toggle('is-done', box.checked));
    document.querySelector('[data-progress]').textContent = `${boxes.filter((box) => box.checked).length} of ${boxes.length} done`;
  };
  // The step in the address, otherwise the first one that is not ticked.
  const show = () => {
    let at = names.indexOf(location.hash.slice(1));
    if (at < 0) at = Math.max(0, boxes.findIndex((box) => !box.checked));
    steps.forEach((step, i) => step.classList.toggle('is-shown', i === at));
    stops.forEach((stop, i) => {
      if (i === at) stop.firstElementChild.setAttribute('aria-current', 'step');
      else stop.firstElementChild.removeAttribute('aria-current');
    });
    back.classList.toggle('is-off', at === 0);
    next.classList.toggle('is-off', at === names.length - 1);
    back.href = `#${names[Math.max(0, at - 1)]}`;
    next.href = `#${names[Math.min(names.length - 1, at + 1)]}`;
    return steps[at];
  };
  guide.addEventListener('click', (event) => {
    const link = event.target.closest('a[href^="#"]');
    if (!link) return;
    event.preventDefault();   // no jump: the step appears in place
    history.pushState(null, '', link.getAttribute('href'));
    const heading = show().querySelector('h2');
    heading.tabIndex = -1;
    heading.focus({ preventScroll: true });
    if (guide.getBoundingClientRect().top < 0) guide.scrollIntoView();
  });
  window.addEventListener('popstate', show);
  boxes.forEach((box) => box.addEventListener('change', () => {
    progress();
    try { localStorage.setItem(key, JSON.stringify(boxes.map((b) => b.checked))); } catch { /* no storage */ }
  }));
  progress();
  show();
}
