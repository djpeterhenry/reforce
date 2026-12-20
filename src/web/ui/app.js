// reforce web control UI. Plain JS, no build step; served from the binary.
// Talks to /api/library (once), /api/events (SSE state pushes) and
// /api/command (JSON commands). The engine owns all state; this page only
// renders snapshots and posts commands.
'use strict';
(() => {
  const MAIN = ['flowfield', 'waveshape', 'colormap'];
  const EXTRA = ['union', 'particle', 'sprite', 'movie', 'object', 'dancer'];
  // Card key -> engine layer: the Movie sprites card drives the Sprite layer's movie half.
  const layerOf = (key) => (key === 'movie' ? 'sprite' : key);
  const TITLES = {
    flowfield: 'FlowField', waveshape: 'WaveShape', colormap: 'ColorMap',
    union: 'FlowField Union', particle: 'Particles', sprite: 'Image sprites', movie: 'Movie sprites',
    object: 'Objects', dancer: 'Dancers',
  };

  // A favorite's type as a small emoji in the favorites bar (Peter 2026-11-26: the type's name took up room); the
  // full name stays in the button's tooltip.
  const KIND_EMOJI = {
    flowfield: '🌀', waveshape: '〰️', colormap: '🎨', union: '🔀', particle: '✨', sprite: '🖼️', movie: '🎬',
    object: '🧊', dancer: '💃',
  };

  const $ = (sel, root = document) => root.querySelector(sel);
  // DOM writes only when the value changes: the live event runs at 20 Hz and every
  // text write would otherwise cost a style + layout pass.
  const setText = (el, t) => { if (el && el.textContent !== t) el.textContent = t; };
  // Progress bars and meters scale with a transform (no layout), see app.css.
  const setScale = (el, axis, f) => {
    if (!el) return;
    const v = `scale${axis}(${Math.max(0, Math.min(1, f || 0)).toFixed(3)})`;
    if (el.style.transform !== v) el.style.transform = v;
  };
  const token = new URLSearchParams(location.search).get('token') || '';
  const api = (path) => token ? `${path}${path.includes('?') ? '&' : '?'}token=${encodeURIComponent(token)}` : path;

  const store = {
    get(k) { try { return localStorage.getItem(k); } catch { return null; } },
    set(k, v) { try { localStorage.setItem(k, v); } catch { /* private mode */ } },
  };
  // A collapsible section that remembers, per browser, whether it was open.
  const rememberOpen = (el, key) => {
    if (!el) return;
    el.open = store.get(key) === '1';
    el.addEventListener('toggle', () => store.set(key, el.open ? '1' : '0'));
  };
  // Slider label formats.
  const pct = (x) => Math.round(x * 100) + '%';
  const fmtInt = (x) => String(Math.round(x));

  let library = { layers: [], themes: [] };
  let state = null;
  let stateAt = 0;
  const views = new Map();

  // ------------------------------------------------------------ helpers
  let toastTimer = 0;
  function toast(msg, kind = 'error') {
    const t = $('#toast');
    t.textContent = msg;
    t.className = `toast ${kind === 'info' ? 'info' : ''}`;
    t.hidden = false;
    clearTimeout(toastTimer);
    toastTimer = setTimeout(() => { t.hidden = true; }, 3500);
  }

  async function post(cmd) {
    try {
      const r = await fetch(api('/api/command'), {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify(cmd),
      });
      if (!r.ok) {
        let msg = `HTTP ${r.status}`;
        try { msg = (await r.json()).error || msg; } catch { /* not JSON */ }
        toast(msg);
      } else {
        // Any saved setting (slideshow sliders, Rhythm, Dancers, lights, backdrop...) can fail to save.
        try {
          const j = await r.json();
          if (j.saveError) toast(`Applied, but not saved: ${j.saveError}`);
        } catch { /* not JSON */ }
      }
    } catch {
      toast('Not connected to reforce');
    }
  }

  const fmtSec = (s) => (s >= 100 || Number.isInteger(s) ? s.toFixed(0) : s.toFixed(1)) + ' s';
  // Spawn intervals: 0 = off; minutes from 2 min up.
  const fmtSpan = (s) => (s <= 0 ? 'off' : s >= 120 ? `${+(s / 60).toFixed(1)} min` : fmtSec(s));
  const libLayer = (key) => library.layers.find((l) => l.key === key) || { key, configs: [], categories: [], blendModes: [] };
  const stateLayer = (key) => state && state.layers ? state.layers.find((l) => l.key === key) : undefined;
  // ---- Favorites (reforce.Favorites): top bar buttons + stars in the lists.
  let favorites = [];
  let favSaving = false;
  let favEditing = false;  // the bar's ★ clicked: each favorite shows a ✕ that removes it (Peter 2026-12-05)
  const isFav = (layer, id) => favorites.some((f) => f.layer === layer && f.id === id);
  async function loadFavorites() {
    try {
      const r = await fetch(api('/api/favorites'));
      if (r.ok) {
        const j = await r.json();
        favorites = j.favorites || [];
        favSaving = !!j.canSave;
      }
    } catch { /* not connected */ }
    renderFavorites();
  }
  // On or off (`on` undefined: the other way); false when it failed (already reported). `quiet`: no re-render.
  async function setFavorite(layer, id, on) {
    try {
      const r = await fetch(api('/api/favorites'), {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ layer, id, on }),
      });
      const j = await r.json();
      if (!r.ok) { toast(j.error || `HTTP ${r.status}`); return false; }
      favorites = j.favorites || [];
      if (!j.canSave) toast('Favorite kept for this run only (no settings file)');
      return true;
    } catch { toast('Not connected to reforce'); return false; }
  }
  function favoritesChanged(layers) {
    if (!favorites.length) favEditing = false;
    renderFavorites();
    for (const v of views.values()) if (layers.has(layerOf(v.key)) && v.list) renderList(v);
  }
  async function toggleFavorite(layer, id) {
    if (await setFavorite(layer, id, !isFav(layer, id))) favoritesChanged(new Set([layer]));
  }
  async function removeAllFavorites() {
    if (!favorites.length || !confirm(`Remove all ${favorites.length} favorites from the bar?`)) return;
    const layers = new Set();
    for (const f of [...favorites]) {
      if (!(await setFavorite(f.layer, f.id, false))) break;
      layers.add(f.layer);
    }
    favoritesChanged(layers);
  }
  // Favorites in the order they appear in the cards (Peter 2026-11-24): card by card as the page reads (left to right,
  // top to bottom), then down each card's list; ones no longer in any list last, in the order they were added.
  function sortedFavorites() {
    const rank = new Map();  // layer + id -> [card, place in its list]
    const cards = [...views.values()].filter((v) => v.root && v.configs)
      .sort((a, b) => (a.root.compareDocumentPosition(b.root) & Node.DOCUMENT_POSITION_FOLLOWING ? -1 : 1));
    cards.forEach((v, ci) => listOrder(v).forEach((c, i) => {
      const k = `${layerOf(v.key)}\n${c.id}`;
      if (!rank.has(k)) rank.set(k, [ci, i]);
    }));
    const none = [Infinity, Infinity];
    return favorites.map((f, i) => [rank.get(`${f.layer}\n${f.id}`) || none, i, f])
      .sort((a, b) => a[0][0] - b[0][0] || a[0][1] - b[0][1] || a[1] - b[1]).map((x) => x[2]);
  }
  function renderFavorites() {
    const box = $('#favButtons');
    if (!box) return;
    box.replaceChildren();
    const edit = $('#favEdit');
    if (edit) {
      edit.setAttribute('aria-pressed', String(favEditing));
      $('#favs').classList.toggle('editing', favEditing);
    }
    // The search field (Peter 2026-12-10: "I have trouble scanning all the favorites"): only the favorites whose
    // name (or id) has every word; not while removing them.
    const sf = $('#favSearch');
    const words = sf && !favEditing ? sf.value.toLowerCase().split(/\s+/).filter(Boolean) : [];
    let shown = 0;
    for (const f of sortedFavorites()) {
      if (f.layer === 'sprite' && isHidden(f.id)) continue;  // hidden: reforce would refuse it
      const lib = libLayer(f.layer);
      const cfg = lib.configs.find((c) => c.id === f.id);
      const name = (cfg ? cfg.name : f.id.slice(f.id.lastIndexOf('/') + 1)).trim();
      if (words.length) {
        const hay = `${name}\n${f.id}`.toLowerCase();
        if (!words.every((w) => hay.includes(w))) continue;
      }
      ++shown;
      const kind = document.createElement('span');
      kind.className = 'kind';
      const movie = f.layer === 'sprite' && cfg && cfg.movie;
      const kindName = f.layer === 'sprite' ? (movie ? 'Movie sprite' : 'Image sprite')
                                            : (TITLES[f.layer] || f.layer).replace(/s$/, '');
      kind.textContent = KIND_EMOJI[movie ? 'movie' : f.layer] || '•';
      kind.setAttribute('aria-label', kindName);
      // A favorite whose scene is gone (removed or renamed; its ☆ is no longer in any list): grayed out, with a ✕ to
      // remove it. Only once that layer's library has loaded, so nothing is flagged before the lists arrive.
      if (!cfg && lib.configs.length > 0) {
        const m = document.createElement('span');
        m.className = 'fav-missing';
        m.title = `${kindName} ${f.id} is no longer in the library`;
        const x = document.createElement('button');
        x.className = 'fav-remove';
        x.textContent = '✕';
        x.title = `Remove the favorite ${f.id}`;
        x.addEventListener('click', () => toggleFavorite(f.layer, f.id));
        m.append(document.createTextNode(name), kind, x);
        box.append(m);
        continue;
      }
      const b = document.createElement('button');
      b.append(document.createTextNode(name), kind);
      if (favEditing) {
        const x = document.createElement('span');
        x.className = 'fav-x';
        x.textContent = '✕';
        x.setAttribute('aria-hidden', 'true');
        b.append(x);
        b.classList.add('fav-removable');
        b.title = `Remove ${name} from favorites`;
        b.addEventListener('click', () => toggleFavorite(f.layer, f.id));
      } else {
        b.title = `${kindName}: ` + (f.layer === 'sprite' ? `start ${f.id}` : `switch to ${f.id}`);
        b.addEventListener('click', () => post({ layer: f.layer, action: 'switch', config: f.id }));
      }
      box.append(b);
    }
    if (favEditing) {
      const done = document.createElement('button');
      done.className = 'fav-done';
      done.textContent = 'Done';
      done.title = 'Stop removing favorites';
      done.addEventListener('click', () => { favEditing = false; renderFavorites(); });
      const all = document.createElement('button');
      all.className = 'fav-remove-all';
      all.textContent = 'Remove all';
      all.title = 'Remove every favorite from the bar (asks first)';
      all.addEventListener('click', removeAllFavorites);
      box.append(done, all);
    }
    if (!favorites.length) {
      const h = document.createElement('span');
      h.className = 'hint-empty';
      h.textContent = 'Star (☆) a scene in a list to add a button here';
      box.append(h);
    } else if (words.length && !shown) {
      const h = document.createElement('span');
      h.className = 'hint-empty';
      h.textContent = 'No favorite matches';
      box.append(h);
    }
    if (sf) sf.classList.toggle('active', words.length > 0);
  }
  function setupFavSearch() {
    const sf = $('#favSearch');
    if (!sf) return;
    sf.addEventListener('input', renderFavorites);
    sf.addEventListener('keydown', (e) => {
      if (e.key === 'Escape') {
        sf.value = '';
        renderFavorites();
      } else if (e.key === 'Enter') {
        const live = [...$('#favButtons').querySelectorAll(':scope > button:not(.fav-done):not(.fav-remove-all)')];
        if (live.length === 1) live[0].click();
      }
    });
  }

  // `joined`: the sprite cards, whose current is every one on screen joined with ", " (each is marked; a movie's
  // name may carry a note: "Name (beat-synced)").
  const isCurrent = (cfg, ls) => !!ls && !!ls.current &&
    (cfg.id === ls.current || cfg.name === ls.current ||
     (!!ls.joined && ls.alive.some((n) => n === cfg.name || n.startsWith(cfg.name + ' ('))));

  // Debounce: fn runs once calls have stopped for `ms`.
  function debounce(fn, ms) {
    let timer = 0;
    return (...args) => { clearTimeout(timer); timer = setTimeout(() => fn(...args), ms); };
  }
  // Throttle: fn runs at most every `ms`, with a trailing call.
  function throttle(fn, ms) {
    let last = 0, timer = 0, pending = null;
    return (...args) => {
      pending = args;
      const wait = last + ms - Date.now();
      if (wait <= 0) {
        last = Date.now();
        fn(...pending);
        pending = null;
      } else if (!timer) {
        timer = setTimeout(() => {
          timer = 0;
          last = Date.now();
          if (pending) fn(...pending);
          pending = null;
        }, wait);
      }
    };
  }

  // ---- Hidden sprites (reforce.Sprite.Hidden): never started, by the slideshow or by hand.
  // The Image sprites card's "Review images…" opens a grid of every image sprite to hide / show them.
  let hiddenSprites = new Set();  // trimmed, lower-case ids
  let hiddenCanSave = false;
  const hidKey = (id) => id.trim().toLowerCase();
  const isHidden = (id) => hiddenSprites.has(hidKey(id));
  function takeHidden(j) {
    hiddenSprites = new Set((j.hidden || []).map(hidKey));
    hiddenCanSave = !!j.canSave;
  }
  async function loadHidden() {
    try {
      const r = await fetch(api('/api/sprites/hidden'));
      if (r.ok) takeHidden(await r.json());
    } catch { /* not connected */ }
  }
  function hiddenChanged() {
    renderFavorites();
    for (const v of views.values()) if (layerOf(v.key) === 'sprite' && v.list) renderList(v);
    updateReviewButton();
    if ($('#review').open) renderReview(false);
  }
  async function setHidden(ids, on) {
    const before = new Set(hiddenSprites);
    for (const id of ids) on ? hiddenSprites.add(hidKey(id)) : hiddenSprites.delete(hidKey(id));
    hiddenChanged();  // at once; put back if reforce says no
    try {
      const r = await fetch(api('/api/sprites/hidden'), {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ ids, on }),
      });
      const j = await r.json();
      if (!r.ok) throw new Error(j.error || `HTTP ${r.status}`);
      takeHidden(j);
      if (!j.canSave) toast('Kept for this run only (no settings file)', 'info');
    } catch (e) {
      hiddenSprites = before;
      toast(e instanceof TypeError ? 'Not connected to reforce' : `Not changed: ${e.message}`);
    }
    hiddenChanged();
  }
  const imageSprites = () => libLayer('sprite').configs.filter((c) => !c.movie);
  function updateReviewButton() {
    const b = $('#reviewOpen');
    if (!b) return;
    const n = imageSprites().filter((c) => isHidden(c.id)).length;
    b.title = b.title.replace(/ \(\d+ hidden now\)$/, '') + (n ? ` (${n} hidden now)` : '');
  }

  // The grid, grouped by folder ("Abstract", "External/images"; files at the top level under "Sprites").
  const folderOf = (id) => { const i = id.lastIndexOf('/'); return i > 0 ? id.slice(0, i) : 'Sprites'; };
  let reviewShow = 'all';
  function setupReview() {
    const dlg = $('#review');
    $('#reviewDone').addEventListener('click', () => dlg.close());
    $('#reviewSearch').addEventListener('input', () => renderReview(true));
    for (const b of dlg.querySelectorAll('[data-show]')) {
      b.addEventListener('click', () => {
        reviewShow = b.dataset.show;
        for (const o of dlg.querySelectorAll('[data-show]')) o.setAttribute('aria-pressed', String(o === b));
        renderReview(true);
      });
    }
    const body = $('#reviewBody');
    body.addEventListener('click', (e) => {
      const play = e.target.closest('.rv-play');
      if (play) { post({ layer: 'sprite', action: 'switch', config: play.closest('.rv-tile').dataset.id }); return; }
      const pick = e.target.closest('.rv-pick');
      if (pick) { const id = pick.closest('.rv-tile').dataset.id; setHidden([id], !isHidden(id)); return; }
      const all = e.target.closest('.rv-all');
      if (all) setHidden(JSON.parse(all.dataset.ids), all.dataset.on === '1');
    });
    dlg.addEventListener('keydown', (e) => {
      const pick = e.target.closest && e.target.closest('.rv-pick');
      if (!pick || e.metaKey || e.ctrlKey || e.altKey) return;
      if (e.key === 'p' || e.key === 'P') {
        const tile = pick.closest('.rv-tile');
        if (!isHidden(tile.dataset.id)) post({ layer: 'sprite', action: 'switch', config: tile.dataset.id });
        e.preventDefault();
        return;
      }
      const dirs = { ArrowLeft: [-1, 0], ArrowRight: [1, 0], ArrowUp: [0, -1], ArrowDown: [0, 1] };
      const d = dirs[e.key];
      if (!d) return;
      e.preventDefault();
      const picks = [...body.querySelectorAll('.rv-pick')];
      const i = picks.indexOf(pick);
      let next = null;
      if (d[0]) next = picks[i + d[0]];
      else {
        // Up / down: the tile in the next row (across folders) nearest in x.
        const r = pick.getBoundingClientRect();
        const cx = r.left + r.width / 2;
        let best = Infinity, rowTop = null;
        const range = d[1] > 0 ? picks.slice(i + 1) : picks.slice(0, i).reverse();
        for (const p of range) {
          const q = p.getBoundingClientRect();
          if (Math.abs(q.top - r.top) < 2) continue;
          if (rowTop === null) rowTop = q.top;
          if (Math.abs(q.top - rowTop) > 2) break;
          const dx = Math.abs(q.left + q.width / 2 - cx);
          if (dx < best) { best = dx; next = p; }
        }
      }
      if (next) { next.focus(); next.scrollIntoView({ block: 'nearest' }); }
    });
    dlg.addEventListener('close', () => { $('#reviewBody').replaceChildren(); });
  }
  function openReview() {
    const dlg = $('#review');
    $('#reviewSearch').value = '';
    renderReview(true);
    dlg.showModal();
    const first = $('#reviewBody .rv-pick');
    if (first) first.focus();
  }
  // full = rebuild the tiles (filter / search changed); otherwise just restyle them (a hide / show).
  function renderReview(full) {
    const body = $('#reviewBody');
    const all = imageSprites();
    const nHidden = all.filter((c) => isHidden(c.id)).length;
    $('#reviewCount').textContent = `${all.length - nHidden} shown · ${nHidden} hidden`;
    $('#reviewHint').textContent = 'Click an image to hide it. Hidden images never come up, in the slideshow or by hand; ' +
      'click again to bring one back. Keys: arrows move, Space hides / shows, P shows it on screen now.' +
      (hiddenCanSave ? '' : ' (No settings file: changes last for this run.)');
    if (!full) {
      for (const tile of body.querySelectorAll('.rv-tile')) styleTile(tile);
      for (const g of body.querySelectorAll('.rv-group')) styleGroup(g);
      return;
    }
    const focusedId = document.activeElement && document.activeElement.closest('.rv-tile')
      ? document.activeElement.closest('.rv-tile').dataset.id : null;
    const words = $('#reviewSearch').value.toLowerCase().split(/\s+/).filter(Boolean);
    const groups = new Map();
    for (const c of all) {
      if (reviewShow === 'shown' && isHidden(c.id)) continue;
      if (reviewShow === 'hidden' && !isHidden(c.id)) continue;
      if (words.length && !words.every((w) => c.id.toLowerCase().includes(w))) continue;
      const f = folderOf(c.id);
      if (!groups.has(f)) groups.set(f, []);
      groups.get(f).push(c);
    }
    const frag = document.createDocumentFragment();
    for (const [folder, cfgs] of groups) {
      const sec = document.createElement('section');
      sec.className = 'rv-group';
      sec.dataset.ids = JSON.stringify(cfgs.map((c) => c.id));
      const h = document.createElement('h3');
      h.append(document.createTextNode(folder), Object.assign(document.createElement('span'), { className: 'n' }));
      const allBtn = document.createElement('button');
      allBtn.className = 'rv-all';
      allBtn.dataset.ids = sec.dataset.ids;
      h.append(allBtn);
      const grid = document.createElement('div');
      grid.className = 'rv-grid';
      for (const c of cfgs) {
        const tile = document.createElement('div');
        tile.className = 'rv-tile';
        tile.dataset.id = c.id;
        const pick = document.createElement('button');
        pick.className = 'rv-pick';
        const im = document.createElement('span');
        im.className = 'im';
        const img = document.createElement('img');
        img.loading = 'lazy';
        img.decoding = 'async';
        img.alt = '';
        img.src = api(`/api/sprites/image?id=${encodeURIComponent(c.id)}`);
        im.append(img);
        pick.append(im, Object.assign(document.createElement('span'), { className: 'nm', textContent: c.name.trim() }),
          Object.assign(document.createElement('span'), { className: 'badge', textContent: 'Hidden' }));
        const play = document.createElement('button');
        play.className = 'rv-play';
        play.textContent = '▶';
        play.title = 'Show it on screen now';
        play.setAttribute('aria-label', `Show ${c.name.trim()} on screen now`);
        tile.append(pick, play);
        styleTile(tile);
        grid.append(tile);
      }
      sec.append(h, grid);
      styleGroup(sec);
      frag.append(sec);
    }
    if (!groups.size) {
      frag.append(Object.assign(document.createElement('p'), { className: 'rv-empty',
        textContent: !all.length ? 'No image sprites found'
          : reviewShow === 'hidden' && !words.length ? 'Nothing hidden' : 'No match' }));
    }
    body.replaceChildren(frag);
    const back = focusedId && [...body.querySelectorAll('.rv-tile')].find((t) => t.dataset.id === focusedId);
    if (back) $('.rv-pick', back).focus();
  }
  function styleTile(tile) {
    const id = tile.dataset.id;
    const hid = isHidden(id);
    const pick = $('.rv-pick', tile);
    const name = $('.nm', pick).textContent;
    pick.setAttribute('aria-pressed', String(hid));
    pick.title = hid ? `${id}: hidden. Click to bring it back.` : `${id}: click to hide it (never comes up)`;
    pick.setAttribute('aria-label', hid ? `${name}, hidden` : name);
    $('.rv-play', tile).disabled = hid;
  }
  function styleGroup(sec) {
    const ids = JSON.parse(sec.dataset.ids);
    const n = ids.filter(isHidden).length;
    $('.n', sec).textContent = n ? `${ids.length} · ${n} hidden` : String(ids.length);
    const b = $('.rv-all', sec);
    const hideAll = n < ids.length;
    b.textContent = hideAll ? 'Hide all' : 'Show all';
    b.dataset.on = hideAll ? '1' : '0';
    b.title = hideAll ? `Hide every image listed here (${ids.length - n})` : `Bring back every image listed here (${ids.length})`;
  }

  // ------------------------------------------------------------ library list
  function setupLibrary(view, root) {
    const lib = libLayer(layerOf(view.key));
    view.configs = (lib.configs || []).filter((c) =>
      view.key === 'movie' ? !!c.movie : view.key === 'sprite' ? !c.movie : true);
    // Dancers: the generated characters ("Random Disco", ...) first, then the named ones.
    if (view.key === 'dancer') {
      const random = (c) => (/^random /i.test(c.id) ? 0 : 1);
      view.configs = view.configs.map((c, i) => [random(c), i, c]).sort((a, b) => a[0] - b[0] || a[1] - b[1]).map((x) => x[2]);
    }
    view.list = $('.list', root);
    view.search = $('.search', root);
    view.filter = $('.filter', root);
    view.switchBtn = $('.switch', root);
    view.count = $('.count', root);
    view.sel = null;

    const f = view.filter;
    // Objects: browse by group (each one an "Objects: <group>" theme); "All" lists them under group headings.
    view.groups = view.key === 'object' ? (lib.groups || []) : [];
    f.append(new Option(view.groups.length ? 'All groups' : 'All configs', ''));
    for (const g of view.groups) f.append(new Option(g.name, `g:${g.name}`));
    if (view.key === 'movie') f.append(new Option('Beat sync only (♩ BPM)', 'bpm'));
    const saved = store.get(`reforce.filter.${view.key}`);
    if (saved && [...f.options].some((o) => o.value === saved)) f.value = saved;
    f.hidden = f.options.length < 2;  // only "All configs": nothing to pick

    view.search.addEventListener('input', () => renderList(view));
    view.search.addEventListener('keydown', (e) => {
      if (e.key !== 'Enter') return;
      const items = view.list.querySelectorAll('li[data-id]');
      const id = view.sel || (items.length === 1 ? items[0].dataset.id : null);
      if (id) switchTo(view, id);
    });
    f.addEventListener('change', () => {
      store.set(`reforce.filter.${view.key}`, f.value);
      renderList(view);
      updateGroupTheme(view);
    });
    if (view.groups.some((g) => g.theme)) {
      // "Play only <group>": the group's theme (objects from that group only); pressed again: back to Objects.
      const b = document.createElement('button');
      b.className = 'grouptheme';
      b.hidden = true;
      $('.switchrow > span', root).append(b);
      view.groupBtn = b;
      b.addEventListener('click', () => {
        const g = groupOf(view);
        if (!g || !g.theme) return;
        const playing = state && state.theme === g.theme;
        post({ action: 'theme', theme: playing ? 'Objects' : g.theme });
      });
    }
    view.list.addEventListener('click', (e) => {
      const li = e.target.closest('li[data-id]');
      if (!li) return;
      if (e.target.closest('.star')) { toggleFavorite(layerOf(view.key), li.dataset.id); return; }
      if (e.target.closest('.keyflip')) { flipColorKey(view, li.dataset.id); return; }
      select(view, li.dataset.id);
    });
    view.list.addEventListener('dblclick', (e) => {
      if (e.target.closest('.star, .keyflip')) return;
      const li = e.target.closest('li[data-id]');
      if (li) switchTo(view, li.dataset.id);
    });
    view.switchBtn.addEventListener('click', () => { if (view.sel) switchTo(view, view.sel); });
    renderList(view);
    updateGroupTheme(view);
  }

  function groupOf(view) {
    const v = view.filter.value;
    return v.startsWith('g:') ? view.groups.find((g) => `g:${g.name}` === v) : null;
  }

  // The Objects card's group button: shown for a group that has a theme; pressed while that theme plays.
  function updateGroupTheme(view) {
    const b = view.groupBtn;
    if (!b) return;
    const g = groupOf(view);
    b.hidden = !(g && g.theme);
    if (b.hidden) return;
    const playing = !!state && state.theme === g.theme;
    b.setAttribute('aria-pressed', playing ? 'true' : 'false');
    b.classList.toggle('toggle', true);
    b.textContent = playing ? `✓ Playing ${g.name}` : `▶ Play ${g.name}`;
    b.title = playing
      ? `The theme "${g.theme}" is on: the slideshow starts only ${g.name}. Press to go back to the Objects theme (all groups).`
      : `Switch to the theme "${g.theme}": the slideshow starts an object from ${g.name} every 30 s or so, and no others.`;
  }

  function select(view, id) {
    view.sel = id;
    view.list.querySelectorAll('li.sel').forEach((li) => li.classList.remove('sel'));
    const li = [...view.list.children].find((x) => x.dataset.id === id);
    if (li) li.classList.add('sel');
    view.switchBtn.disabled = !id;
  }

  function switchTo(view, id) {
    post({ layer: layerOf(view.key), action: 'switch', config: id });
  }

  // Movie sprites: play the movie with the other ColorKey and keep that (written to its .reforce.txt first, which
  // the movie reads as it starts).
  async function flipColorKey(view, id) {
    const cfg = view.configs.find((c) => c.id === id);
    if (!cfg) return;
    try {
      const r = await fetch(api('/api/movies/colorkey'), {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ id, colorKey: !!cfg.noColorKey }),
      });
      if (!r.ok) {
        let msg = `HTTP ${r.status}`;
        try { msg = (await r.json()).error || msg; } catch { /* not JSON */ }
        toast(`Color key not changed: ${msg}`);
        return;
      }
      const j = await r.json();
      cfg.noColorKey = !j.colorKey;
    } catch {
      toast('Not connected to reforce');
      return;
    }
    select(view, id);
    renderList(view);
    switchTo(view, id);
  }

  // The state a card's list marks as current: the Movie sprites card uses the
  // video state's movie / live sprites (the Sprite layer's own list is images).
  function viewState(view) {
    if (view.key === 'union') {
      // The list marks the Union up next (picked by Prev/Next/the timer), else the last one used.
      const ls = stateLayer('union');
      return ls ? { current: ls.target || ls.current } : ls;
    }
    if (view.key === 'sprite') {
      const ls = stateLayer('sprite');
      return ls ? { ...ls, joined: true, alive: ls.alive || [] } : ls;
    }
    if (view.key !== 'movie') return stateLayer(view.key);
    const names = (state && state.video && state.video.sprites) || [];
    return { current: names.join(', '), alive: names, joined: true };
  }

  function matches(cfg, words, filter) {
    if (filter) {
      if (filter === 'bpm') { if (!(cfg.bpm > 0)) return false; }
      else if (filter === 'beat') { if (!cfg.beat) return false; }
      else if (filter === 'nobeat') { if (cfg.beat) return false; }
      else if (filter.startsWith('g:')) { if (!(cfg.categories || []).includes(filter.slice(2))) return false; }
    }
    if (!words.length) return true;
    const hay = cfg.id.toLowerCase();
    return words.every((w) => hay.includes(w));
  }

  // Objects, all groups: in group order under headings (configs in no group last, under "Other"): [rank, i, cfg].
  function groupOrder(view) {
    const rank = (c) => {
      const i = view.groups.findIndex((g) => (c.categories || []).includes(g.name));
      return i < 0 ? view.groups.length : i;
    };
    return view.configs.map((c, i) => [rank(c), i, c]).sort((a, b) => a[0] - b[0] || a[1] - b[1]);
  }
  // A card's list as it reads with no filter.
  const listOrder = (view) => (view.groups && view.groups.length ? groupOrder(view).map((x) => x[2]) : view.configs);

  function renderList(view) {
    const words = view.search.value.toLowerCase().split(/\s+/).filter(Boolean);
    const filter = view.filter.value;
    const ls = viewState(view);
    const frag = document.createDocumentFragment();
    let n = 0;
    let order = view.configs, heads = null;
    if (!filter && view.groups && view.groups.length) {
      const g = groupOrder(view);
      order = g.map((x) => x[2]);
      heads = g.map(([r]) => (r < view.groups.length ? view.groups[r].name : 'Other'));
    }
    let lastHead = null;
    const hideHidden = layerOf(view.key) === 'sprite';
    let total = 0;
    for (const [idx, cfg] of order.entries()) {
      if (hideHidden && isHidden(cfg.id)) continue;  // hidden sprites: only in Review images
      total++;
      if (!matches(cfg, words, filter)) continue;
      n++;
      if (heads && heads[idx] !== lastHead) {
        lastHead = heads[idx];
        const h = document.createElement('li');
        h.className = 'group';
        h.setAttribute('role', 'presentation');
        h.textContent = lastHead;
        frag.append(h);
      }
      const li = document.createElement('li');
      li.dataset.id = cfg.id;
      li.setAttribute('role', 'option');
      const fav = isFav(layerOf(view.key), cfg.id);
      const star = document.createElement('span');
      star.className = 'star' + (fav ? ' on' : '');
      star.textContent = fav ? '★' : '☆';
      star.title = fav ? 'Remove from favorites' : 'Add to favorites (button at the top)';
      li.append(star);
      // Movies: just the name (their folder is the same for all of them and says nothing).
      const slash = cfg.id.lastIndexOf('/');
      if (slash > 0 && view.key !== 'movie') {
        const d = document.createElement('span');
        d.className = 'dir';
        d.textContent = cfg.id.slice(0, slash + 1);
        li.append(d);
      }
      // The name takes the room the tags (BPM, manual...) don't need.
      li.append(Object.assign(document.createElement('span'), { className: 'nm',
        textContent: view.key === 'movie' ? cfg.name.trim().replace(/_/g, ' ') : cfg.name }));  // (wraps at words)
      if (cfg.parenthesized) {
        li.classList.add('paren');
        const t = document.createElement('span');
        t.className = 'tag';
        t.textContent = 'manual';
        t.title = 'Parenthesized: never picked by the slideshow';
        li.append(t);
      }
      if (cfg.bpm > 0) {
        const t = document.createElement('span');
        t.className = 'tag bpm num';
        t.textContent = String(Math.round(cfg.bpm));  // just the number: the name keeps the width
        t.title = `Beat sync: ${Math.round(cfg.bpm * 10) / 10} BPM (from its .reforce.txt, tools/dance_sync)`;
        li.append(t);
      }
      if (view.key === 'movie') {
        // ColorKey: "no key" stays shown on the movies that play opaque; the others show "▶ no key" on hover (or
        // when selected). Clicking plays the movie the other way and remembers it (its .reforce.txt).
        const t = document.createElement('span');
        t.className = 'tag keyflip' + (cfg.noColorKey ? ' on' : '');
        t.setAttribute('role', 'button');
        t.dataset.st = cfg.noColorKey ? 'no key' : '';
        t.dataset.act = cfg.noColorKey ? '▶ key' : '▶ no key';
        t.title = cfg.noColorKey
          ? 'Plays with no color key: its whole frame opaque in the Syphon alpha and over the camera backdrop (ColorKey = 0 in its .reforce.txt).\nClick: play it keyed (dark parts see-through) and keep it that way.'
          : 'Plays color-keyed: dark parts see-through in the Syphon alpha.\nClick: play it with no key (its whole frame opaque, ColorKey = 0 in its .reforce.txt) and keep it that way.';
        li.append(t);
      }
      if (cfg.beat) {
        const t = document.createElement('span');
        t.className = 'tag bpm';
        t.textContent = '♩';
        t.title = 'Beat-synced: moves, grows or plays on the beat clock (its kind, or BEAT, TEMPO, LINK_*, SYNC_* in its expressions)';
        li.append(t);
      }
      if (isCurrent(cfg, ls)) li.classList.add('cur');
      if (cfg.id === view.sel) li.classList.add('sel');
      frag.append(li);
    }
    if (!n) {
      const li = document.createElement('li');
      li.className = 'empty';
      li.textContent = total ? 'No match' : view.configs.length ? 'All hidden (Review images)' : 'No configs found';
      frag.append(li);
    }
    view.list.replaceChildren(frag);
    const nHidden = hideHidden ? view.configs.length - total : 0;
    view.count.textContent = (total ? `${n} / ${total}` : '') + (nHidden ? ` · ${nHidden} hidden` : '');
    view.lastCurrent = ls ? ls.current : '';
  }

  function markCurrent(view, ls) {
    const cur = ls ? ls.current : '';
    if (cur === view.lastCurrent) return;
    view.lastCurrent = cur;
    const byId = new Map(view.configs.map((c) => [c.id, c]));
    for (const li of view.list.children) {
      const cfg = byId.get(li.dataset.id);
      if (cfg) li.classList.toggle('cur', isCurrent(cfg, ls));
    }
  }

  // ------------------------------------------------------------ main layer cards
  function buildLayer(key) {
    const root = $('#layerTpl').content.firstElementChild.cloneNode(true);
    root.dataset.key = key;
    root.id = `panel-${key}`;
    const view = { key, root, editing: {} };
    $('.lname', root).textContent = TITLES[key];
    view.status = $('.status', root);
    view.current = $('.current', root);
    view.target = $('.target', root);
    view.tname = $('.tname', root);
    view.progress = $('.progress', root);
    view.fill = $('.fill', root);
    view.countdown = $('.countdown', root);
    view.blendinfo = $('.blendinfo', root);
    view.hold = $('.hold', root);
    view.fader = $('.fader', root);
    view.xfade = $('.xfade', root);
    view.faderval = $('.faderval', root);
    view.interval = $('.interval', root);
    view.duration = $('.duration', root);
    view.ival = $('.ival', root);
    view.dval = $('.dval', root);
    view.blend = $('.blend', root);

    $('.prev', root).addEventListener('click', () => post({ layer: key, action: 'prev' }));
    $('.next', root).addEventListener('click', () => post({ layer: key, action: 'next' }));
    view.hold.addEventListener('click', () => {
      const ls = stateLayer(key);
      post({ layer: key, action: ls && ls.held ? 'unhold' : 'hold' });
    });

    // Crossfader: dragging takes over the weight; letting go releases it.
    const sendFader = throttle((w) => post({ layer: key, action: 'fader', weight: w }), 60);
    view.xfade.addEventListener('input', () => {
      view.fading = true;
      view.faderval.textContent = Number(view.xfade.value).toFixed(2);
      sendFader(Number(view.xfade.value));
    });
    const release = () => {
      if (!view.fading) return;
      setTimeout(() => {
        post({ layer: key, action: 'release' });
        view.fading = false;
      }, 80);  // after the throttled trailing fader call
    };
    view.xfade.addEventListener('change', release);
    view.xfade.addEventListener('pointerup', release);
    view.xfade.addEventListener('touchend', release);
    view.xfade.addEventListener('blur', release);

    // Interval / transition sliders: label live, send on release.
    const slider = (input, label, action) => {
      const mark = () => { view.editing[action] = Date.now() + 1500; };
      input.addEventListener('pointerdown', mark);
      input.addEventListener('focus', mark);
      input.addEventListener('input', () => { mark(); label.textContent = fmtSec(Number(input.value)); });
      input.addEventListener('change', () => {
        mark();
        post({ layer: key, action, seconds: Number(input.value) });
      });
    };
    slider(view.interval, view.ival, 'interval');
    slider(view.duration, view.dval, 'duration');

    view.blend.addEventListener('change', () => post({ layer: key, action: 'blend', mode: view.blend.value }));

    setupLibrary(view, root);
    views.set(key, view);
    return root;
  }

  function setSlider(view, input, label, action, value) {
    if ((view.editing[action] || 0) > Date.now()) return;
    if (value > Number(input.max)) input.max = String(Math.ceil(value));
    input.value = String(value);
    label.textContent = fmtSec(value);
  }

  function statusText(ls) {
    if (!ls) return ['not active', 'off'];
    if (ls.pending) return ['preparing…', 'morph'];
    if (ls.transitioning) return [`${ls.crossfaderHeld ? 'manual' : 'morph'} ${Math.round((ls.crossfaderHeld ? ls.weight : ls.progress) * 100)}%`, 'morph'];
    if (!ls.slideshowEnabled) return ['slideshow off', 'off'];
    if (ls.held) return ['held', 'held'];
    return ['playing', ''];
  }

  // The parts that move during a transition (status %, progress bar, crossfader): full state and live event.
  function updateProgress(view, ls) {
    const [text, cls] = statusText(ls);
    setText(view.status, text);
    const sc = `chip status ${cls}`;
    if (view.status.className !== sc) view.status.className = sc;
    if (!ls) return;
    view.progress.classList.toggle('pending', !!ls.pending);
    setScale(view.fill, 'X', ls.transitioning ? (ls.crossfaderHeld ? ls.weight : ls.progress) : 0);
    if (!view.fading) {
      const w = ls.transitioning ? ls.weight : 0;
      const wv = String(w);
      if (view.xfade.value !== wv) view.xfade.value = wv;
      setText(view.faderval, ls.transitioning ? w.toFixed(2) : '');
    }
  }

  function updateLayer(view, ls) {
    updateProgress(view, ls);
    if (!ls) {
      setText(view.current, '—');
      return;
    }
    setText(view.current, ls.current || '—');
    view.current.title = ls.current || '';
    const showTarget = (ls.transitioning || ls.pending) && ls.target;
    view.target.classList.toggle('on', !!showTarget);
    setText(view.tname, showTarget ? ls.target : '');

    const extra = [];
    if (ls.morphDepth > 1) extra.push(`depth ${ls.morphDepth}`);
    if (ls.unionName) extra.push(`Union: ${ls.unionName}`);
    else if (ls.unionDue) extra.push('Union next');
    view.blendinfo.textContent = extra.join(' · ');

    view.hold.setAttribute('aria-pressed', ls.held ? 'true' : 'false');
    view.hold.textContent = ls.held ? 'Held' : 'Hold';

    view.fader.classList.toggle('held', !!ls.crossfaderHeld);

    setSlider(view, view.interval, view.ival, 'interval', ls.interval);
    setSlider(view, view.duration, view.dval, 'duration', ls.transitionDuration);

    const modes = ls.blendModes || [];
    const sig = modes.join('|');
    if (view.blendSig !== sig) {
      view.blendSig = sig;
      view.blend.replaceChildren(...modes.map((m) => new Option(m, m)));
      view.blend.closest('.field').hidden = !modes.length;
    }
    if (document.activeElement !== view.blend) view.blend.value = ls.blendMode;

    markCurrent(view, ls);
  }

  function tickCountdowns() {
    if (!state) return;
    tickDropAges();
    renderGoodMixStatus();
    const dt = (performance.now() - stateAt) / 1000;
    for (const key of MAIN) {
      const view = views.get(key);
      const ls = stateLayer(key);
      if (!view || !ls) continue;
      let txt = '';
      if (ls.transitioning) txt = `${fmtSec(ls.transitionDuration)} transition`;
      else if (ls.nextSwitchIn >= 0) txt = `next in ${Math.max(0, ls.nextSwitchIn - dt).toFixed(0)} s`;
      else if (ls.held) txt = 'slideshow held';
      setText(view.countdown, txt);
    }
  }

  // ------------------------------------------------------------ extra layers
  function buildExtra(key) {
    const root = $('#extraTpl').content.firstElementChild.cloneNode(true);
    root.dataset.key = key;
    const layer = layerOf(key);
    const view = { key, root, editing: {} };
    $('.lname', root).textContent = key === 'union' ? 'Union' : TITLES[key];
    view.status = $('.status', root);
    view.current = $('.current', root);
    $('.prev', root).addEventListener('click', () => post({ layer, action: 'prev' }));
    $('.next', root).addEventListener('click', () =>
      key === 'movie' ? post({ command: 'nextmovie:sprite' }) : post({ layer, action: 'next' }));
    if (key === 'union') {
      $('.prev', root).title = 'Previous Union for the next FlowField transition';
      $('.next', root).title = 'Next Union for the next FlowField transition';
      view.clear = document.createElement('button');
      view.clear.textContent = 'Clear';
      view.clear.title = 'No Union: cancel a pending one, or morph from a Union blend to the plain FlowField';
      view.clear.addEventListener('click', () => post({ command: 'kill:union' }));
      // Auto: the Union timer (the Union layer's slideshow) on/off.
      view.auto = document.createElement('button');
      view.auto.className = 'toggle';
      view.auto.textContent = 'Auto';
      view.auto.setAttribute('aria-pressed', 'false');
      view.auto.title = 'Union timer on/off: when on, a FlowField transition uses a Union every “Every” seconds';
      view.auto.addEventListener('click', () => {
        const ls = stateLayer('union');
        post({ layer, action: 'slideshow', on: !(ls && ls.slideshowEnabled) });
      });
      $('.row.buttons', root).append(view.clear, view.auto);
      $('summary', root).firstChild.textContent = 'Union library ';
    } else {
      $('.prev', root).hidden = true;  // Particles/Sprites/Objects: "next" starts one more
      $('.next', root).textContent = 'Start next';
      const clear = document.createElement('button');
      clear.textContent = 'Clear';
      const kill = { particle: 'kill:particle', sprite: 'kill:sprite:images', movie: 'kill:sprite:movies',
                     object: 'kill:object', dancer: 'kill:dancer' }[key];
      clear.title = key === 'movie' ? 'Fade out every movie and live video sprite'
        : key === 'sprite' ? 'Fade out every image sprite'
        : key === 'object' ? 'Fade out the objects (trees wither back to the root)'
        : key === 'dancer' ? 'Every generated dancer waves goodbye and leaves the stage (stream guests stay)' : 'Fade out every particle';
      if (key === 'object') $('.next', root).title = 'Start the next object (the one showing fades out under it)';
      if (key === 'dancer') $('.next', root).title = 'Bring on the next dancer (with Max dancers on stage, the oldest generated dancer leaves; guests stay)';
      clear.addEventListener('click', () => post({ command: kill }));
      $('.row.buttons', root).append(clear);
      if (key === 'sprite') {
        const review = document.createElement('button');
        review.id = 'reviewOpen';
        review.textContent = 'Review images…';
        review.title = 'Go through every image sprite and hide the ones you don\'t want: hidden images never come up, ' +
          'in the slideshow or by hand. Saved to settings.json (reforce.Sprite.Hidden)';
        review.addEventListener('click', openReview);
        const row = document.createElement('div');
        row.className = 'row buttons';  // its own row: the card is narrow
        row.append(review);
        $('.row.buttons', root).after(row);
      }
      if (key === 'movie') {
        // Movie sprite controls (handlers and state are in the Video code: setupVideo, updateVideo). No live
        // (camera / Syphon) sprites here: the camera goes under the visuals as the Camera backdrop (Peter 2026-11-22).
        const row = document.createElement('div');
        row.className = 'row buttons movierow';  // wraps: the checkboxes go under the button in a narrow card
        row.innerHTML = `
          <button id="vHoldSprites" title="The movie sprite playing now loops and stays until you stop it (this playback only)">⟳ Loop until stopped</button>
          <label class="beatsync" title="Movies with a BPM (found by tools/dance_sync), as sprites or on the color layer, play locked to the beat: Link when it runs, else the audio. Saved to settings.json (reforce.Video.BeatSync)"><input type="checkbox" id="vBeatSync"> Beat sync <em id="vBeatClock"></em></label>
          <label class="beatsync" title="Movie and live sprites in full color, drawn over the visualizer (alpha = fade × (0.5 + 0.5 × Mix)) instead of as luminance in it. Off = G-Force. Saved to settings.json (reforce.MovieSprite.Color)"><input type="checkbox" id="vSpriteColor"> Full color</label>`;
        $('.row.buttons', root).after(row);
      }
    }
    view.note = document.createElement('div');
    view.note.className = 'note';
    root.insertBefore(view.note, $('.row.buttons', root));
    // Who is alive: below the buttons and collapsed (remembered per browser), so a new one never moves "Start next".
    view.alive = document.createElement('details');
    view.alive.className = 'alive';
    view.alive.hidden = true;
    view.aliveSum = document.createElement('summary');
    view.aliveCount = document.createElement('span');
    view.aliveSum.append(view.aliveCount);
    view.aliveList = document.createElement('div');
    view.aliveList.className = 'alive-list';
    view.alive.append(view.aliveSum, view.aliveList);
    $('.row.buttons', root).after(view.alive);
    rememberOpen(view.alive, `reforce.aliveOpen.${key}`);
    view.countdown = $('.countdown', root);
    const spawn = $('.settings.spawn', root);
    {
      // Spawn settings (Union: its timer): sent (and saved to settings.json) when the slider is released.
      spawn.hidden = false;
      const all = {
        interval: { input: $('.interval', root), label: $('.ival', root), action: 'interval', field: 'interval', fmt: fmtSpan },
        life: { input: $('.life', root), label: $('.lval', root), action: 'life', field: 'spawnDuration', fmt: fmtSec },
        movie: { input: $('.movie-interval', root), label: $('.mval', root), action: 'movieinterval', field: 'movieInterval', fmt: fmtSpan },
      };
      // Sprite Mix (PLAN 5K): one per sprite card; state field spriteMix / movieSpriteMix of the Sprite layer.
      const fmtMix = (x) => x.toFixed(2);
      const mix = { input: $('.mix', root), label: $('.xval', root), action: 'spritemix', fmt: fmtMix,
                    field: key === 'movie' ? 'movieSpriteMix' : 'spriteMix',
                    body: (v) => ({ action: 'spritemix', target: key === 'movie' ? 'movie' : 'sprite', value: v }) };
      // Param (PARAM) only feeds object scenes: no control on the other cards until it does something there.
      if (key !== 'object') $('.field.paramfield', root).remove();
      if (key === 'union') {
        $('.field.movie', root).remove();
        $('.life', root).closest('.field').remove();
        $('.field.mixfield', root).remove();
        const iv = $('.interval', root);
        iv.min = '10';  // a Union interval of 0 is not "none" (the engine ignores it): Auto turns the timer off
        iv.closest('.field').title = 'How often a FlowField transition uses a Union: seconds from one Union to the next '
          + '(±10%; the Union waits for the next FlowField change). Saved to settings.json '
          + '(FlowField Union.Slideshow.Interval.Duration).';
        $('.ilabel', root).textContent = 'Every';
        view.sliders = [all.interval];
      } else if (key === 'movie') {
        $('.interval', root).closest('.field').remove();
        $('.life', root).closest('.field').remove();
        view.sliders = [all.movie, mix];
        $('.field.movie span', root).firstChild.textContent = 'Interval ';
      } else {
        $('.field.movie', root).remove();
        view.sliders = [all.interval, all.life];
        if (key === 'sprite') view.sliders.push(mix);
        else $('.field.mixfield', root).remove();
        // Interval, Duration and Mix (sprites) or Parameter (objects) side by side, one row (Peter 2026-12-10).
        if (key === 'sprite' || key === 'object') $('.settings.spawn', root).classList.add('three');
        if (key === 'object') {
          // The objects' parameter (PARAM): a slider (at once) and a sweep to the other end.
          const pin = $('.param', root), pval = $('.pval', root);
          view.param = { input: pin, label: pval, editing: 0 };
          const markP = () => { view.param.editing = Date.now() + 1500; };
          pin.addEventListener('pointerdown', markP);
          pin.addEventListener('input', () => { markP(); pval.textContent = Number(pin.value).toFixed(2); });
          pin.addEventListener('change', () => { markP(); post({ command: `objparam:${Number(pin.value)}` }); });
          $('.param-sweep', root).addEventListener('click', () => post({ command: 'objparam:sweep' }));
          $('.interval', root).closest('.field').title = 'Seconds from one slideshow start to the next (±10%); a start '
            + 'waits while an object, organic or solid, or a movie is showing (reforce.Slideshow.OneFeature). '
            + 'At 0 the slideshow starts none. A theme with Object.Slideshow.Interval.Duration (the Objects themes) '
            + 'sets its own; saved to settings.json, this one applies to every other theme.';
          $('.life', root).closest('.field').title = 'Seconds at full strength, between the fade-in and fade-out (±20%). '
            + 'An object\'s own PBar (bars) or PDur wins. Saved to settings.json.';
        }
        if (key === 'dancer') {
          // No current-name line either (several dancers at once: it was always empty; Peter 2026-12-10).
          view.current.hidden = true;
          // No Interval or Duration here (Peter 2026-12-10: "could probably be removed entirely"): the Dance Party
          // theme sets its own interval; Dancer.Duration and the interval stay in settings.json as they are.
          $('.interval', root).closest('.field').remove();
          $('.life', root).closest('.field').remove();
          view.sliders = [];
          setupDancerControls(spawn);
          // No library list: the style buttons make new dancers and Past guests brings back guests.
          $('.library', root).hidden = true;
        }
      }
      for (const sl of view.sliders) {
        const mark = () => { view.editing[sl.action] = Date.now() + 1500; };
        sl.input.addEventListener('pointerdown', mark);
        sl.input.addEventListener('focus', mark);
        sl.input.addEventListener('input', () => { mark(); sl.label.textContent = sl.fmt(Number(sl.input.value)); });
        sl.input.addEventListener('change', () => {
          mark();
          post(sl.body ? sl.body(Number(sl.input.value)) : { layer, action: sl.action, seconds: Number(sl.input.value) });
        });
      }
    }
    setupLibrary(view, root);
    views.set(key, view);
    return root;
  }

  function updateExtra(view, ls) {
    let status = 'not active', cls = 'off', note = '';
    if (view.key === 'union') {
      const ff = stateLayer('flowfield');
      if (ls) {
        status = ls.slideshowEnabled ? (ls.held ? 'held' : 'on timer') : 'slideshow off';
        cls = ls.held ? 'held' : (ls.slideshowEnabled ? '' : 'off');
      }
      const next = ls && ls.target;
      if (ff && ff.unionName) note = ff.transitioning ? `Shaping the current FlowField transition: ${ff.unionName}.`
                                                      : `Holding the blend from ${ff.unionName} until the next FlowField change.`;
      if (next) note = `${note ? `${note} ` : ''}Up next: ${next}.`;
      else if (!note) note = 'Prev/Next or a pick from the list sets the Union the next FlowField transition uses.';
      if (view.clear) view.clear.disabled = !(ff && (ff.unionName || ff.unionDue));
      if (view.auto) view.auto.setAttribute('aria-pressed', ls && ls.slideshowEnabled ? 'true' : 'false');
    } else if (!ls) {
      note = 'Not active in the engine yet; commands are ignored.';
    } else {
      [status, cls] = statusText(ls);
      const alive = viewState(view).alive;
      if (view.alive) {
        view.alive.hidden = !alive;
        if (alive) {
          const label = view.key === 'dancer' ? 'On stage' : 'Alive';
          setText(view.aliveCount, alive.length ? `${label} (${alive.length})` : `${label}: none right now`);
          if (!view.aliveList.hidden) setText(view.aliveList, alive.join(', '));
        }
      }
    }
    const cur = viewState(view);
    view.status.textContent = status;
    view.status.className = `chip status ${cls}`;
    if (view.key === 'union') {
      const ls2 = ls || {};
      const ff = stateLayer('flowfield');
      view.current.textContent = ls2.target ? `Next: ${ls2.target}`
        : ff && ff.unionName ? `Now: ${ff.unionName}`
        : ls2.current ? `Last: ${ls2.current}` : '—';
    } else view.current.textContent = cur && cur.current ? cur.current : '—';
    view.current.title = view.current.textContent;  // one line (ellipsis): the full text on hover
    view.note.textContent = note;
    if (view.sliders && ls) {
      for (const sl of view.sliders) {
        let v = Number(ls[sl.field]);
        if (!Number.isFinite(v) || (view.editing[sl.action] || 0) > Date.now()) continue;
        if (sl.inf && v === 0) v = sl.inf;  // forever: the ∞ step
        else if (sl.inf && v >= sl.inf) {  // a long saved duration: move ∞ up past it
          sl.inf = Math.ceil(v) + 1;
          sl.input.max = String(sl.inf);
        } else if (v > Number(sl.input.max)) sl.input.max = String(Math.ceil(v));
        sl.input.value = String(v);
        sl.label.textContent = sl.fmt(v);
      }
      extraCountdown(view, ls);
    }
    markCurrent(view, cur);
  }

  function extraCountdown(view, ls) {
    if (!view.sliders || !ls || !view.countdown) return;
    {
      let txt = '';
      if (view.key === 'union') {
        const ff = stateLayer('flowfield');
        if (ff && ff.unionDue) txt = 'Union waits for the next FlowField change';
        else if (!ls.playlistSize) txt = 'no Unions in the slideshow';
        else if (!ls.slideshowEnabled) txt = 'timer off';
        else if (ls.held) txt = 'timer held';
        else if (ls.nextSwitchIn >= 0) txt = `next Union in ${Math.round(ls.nextSwitchIn)} s`;
      } else if (view.key === 'movie') {
        if (!ls.moviePlaylistSize) txt = 'no movies in the slideshow';
        else if (ls.movieInterval > 0 && ls.nextMovieIn >= 0) txt = `next movie in ${Math.round(ls.nextMovieIn)} s`;
      } else if (ls.interval > 0 && ls.nextSwitchIn >= 0) {
        const what = { sprite: 'image', object: 'object', dancer: 'dancer' }[view.key] || 'particle';
        txt = `next ${what} in ${Math.round(ls.nextSwitchIn)} s`;
      }
      setText(view.countdown, txt);
    }
  }

  // ------------------------------------------------------------ meters + Link (full state and live event)
  // full: also the tooltips (attribute writes are not free at 20 Hz).
  function updateMeters(au, full) {
    const meters = $('#meters');
    if (!meters) return;
    if (meters.hidden !== !au) meters.hidden = !au;
    if (!au) { setLink(null); return; }
    // BASS / MID / TREBLE are ~0..2 (1 = loud for that band); BEAT is a 0..1 pulse.
    for (const m of meters.querySelectorAll('.meter')) {
      const v = Number(au[m.dataset.k]) || 0;
      setScale(m.firstElementChild, 'Y', v / (m.dataset.k === 'beat' ? 1 : 2));
      if (full) m.title = `${m.dataset.k.toUpperCase()} ${v.toFixed(2)}`;
    }
    setText($('#bpm'), au.tempo > 0 ? `${Number(au.tempo).toFixed(0)} BPM` : '– BPM');
    setLink(au.link, full);
  }

  // Ableton Link (Phase 5H): peers, session tempo and the beat in the bar. The bar
  // position runs on here from the last report and the session tempo (a timer set to
  // the next beat), so the dots step on the beat whatever the push timing.
  let linkRef = null;
  let linkTimer = 0;
  function setLink(lk, full) {
    const lel = $('#link');
    if (lel.hidden !== !lk) lel.hidden = !lk;
    linkRef = lk ? { ...lk, at: performance.now() } : null;
    if (lk) {
      lel.classList.toggle('on', !!lk.on);
      lel.classList.toggle('joining', !lk.on && !!lk.joining);
      setText($('#linkInfo'), lk.on
        ? `${Number(lk.bpm).toFixed(1)} BPM · ${lk.peers} peer${lk.peers === 1 ? '' : 's'}`
        : lk.joining ? 'joining…' : lk.listening ? 'listening' : 'no peers');
      if (full) {
        const n = Math.max(1, Math.round(lk.quantum || 4));
        lel.title = lk.on ? `Ableton Link: linked with ${lk.peers} app${lk.peers === 1 ? '' : 's'}, following the session tempo. Beat ${Number(lk.beat).toFixed(2)}, bar position ${Number(lk.phase).toFixed(2)} of ${n}`
          : lk.joining ? 'Ableton Link: found another Link app, joining its session (reforce takes its tempo)'
          : lk.listening ? 'Ableton Link: listening for rekordbox (Performance mode, LINK on) or another Link app. reforce joins once one runs and follows its tempo'
          : 'Ableton Link: on, no other Link app in the session';
      }
    }
    linkTick();
  }

  function linkTick() {
    clearTimeout(linkTimer);
    const lk = linkRef;
    if (!lk) return;
    const dots = $('#linkBar').children;
    const n = Math.max(1, Math.round(lk.quantum || 4));
    let at = -1;
    if (lk.on && lk.bpm > 0) {
      const msPerBeat = 60000 / lk.bpm;
      const ph = Number(lk.phase) + (performance.now() - lk.at) / msPerBeat;
      at = ((Math.floor(ph) % n) + n) % n;
      // Wake just after the next beat; a newer report (20 Hz) replaces this timer anyway.
      if (!document.hidden) linkTimer = setTimeout(linkTick, (Math.floor(ph) + 1 - ph) * msPerBeat + 4);
    }
    for (let k = 0; k < dots.length; ++k) {
      const hide = k >= n;
      if (dots[k].hidden !== hide) dots[k].hidden = hide;
      dots[k].classList.toggle('lit', k === at);
    }
  }

  // Stats line (fps, sim rate, clock, p99): full state, and fps/clock from the live event.
  function updateStats(s) {
    const parts = [];
    if (s.fps) parts.push(`${s.fps.toFixed(0)} fps`);
    // The sim rate only when it differs from the display rate (keeps the top bar on one row).
    if (!s.fps || Math.abs(Number(s.simRate) - s.fps) >= 1.5) parts.push(`sim ${Number(s.simRate).toFixed(0)} Hz`);
    if (typeof s.simTime === 'number') {
      const t = Math.floor(s.simTime);
      parts.push(`${Math.floor(t / 60)}:${String(t % 60).padStart(2, '0')}`);
    }
    const pf = s.perf;
    if (pf && pf.frames) {
      parts.push(`p99 ${Number(pf.p99).toFixed(1)} ms`);
      parts.push(`${pf.hitches} hitch${pf.hitches === 1 ? '' : 'es'}`);
    }
    const st = $('#stats');
    setText(st, parts.join(' · '));
    if (st.title !== st.textContent) st.title = st.textContent;
  }

  // ------------------------------------------------------------ global bar
  function setupGlobal() {
    const theme = $('#theme');
    theme.addEventListener('change', () => post({ action: 'theme', theme: theme.value }));
    $('#slideshowAll').addEventListener('click', () => {
      const on = !(state && state.slideshow && state.slideshow.allOn);
      post({ layer: 'all', action: 'slideshow', on });
    });
    $('#holdAll').addEventListener('click', () => {
      const held = state && state.slideshow && state.slideshow.allHeld;
      post({ layer: 'all', action: held ? 'unhold' : 'hold' });
    });
    $('#lights').addEventListener('click', () => {
      const on = !(state && state.video && state.video.lights && state.video.lights.on);
      post({ action: 'videoset', key: 'lights', value: on });
    });
    $('#windowVisuals').addEventListener('click', () => {
      const on = !(state && state.video && state.video.windowVisuals);
      post({ action: 'videoset', key: 'windowvisuals', value: on });
    });
  }

  function updateGlobal(s) {
    const theme = $('#theme');
    const names = ['(Standard)', ...(s.themes && s.themes.length ? s.themes : library.themes)];
    const sig = names.join('|');
    if (theme.dataset.sig !== sig) {
      theme.dataset.sig = sig;
      theme.replaceChildren(...names.map((n) => new Option(n, n)));
    }
    if (document.activeElement !== theme) theme.value = s.theme;
    const ov = views.get('object');
    if (ov) updateGroupTheme(ov);
    if (ov && ov.param && typeof s.objectParam === 'number') {
      if (Date.now() > ov.param.editing && document.activeElement !== ov.param.input) {
        ov.param.input.value = String(s.objectParam);
        ov.param.label.textContent = s.objectParam.toFixed(2);
      }
      const sweeping = Math.abs((s.objectParamTarget ?? s.objectParam) - s.objectParam) > 1e-3;
      const sb = ov.param.input.closest('.paramfield').querySelector('.param-sweep');
      sb.setAttribute('aria-pressed', sweeping ? 'true' : 'false');
    }

    const ss = s.slideshow || {};
    const sa = $('#slideshowAll');
    sa.setAttribute('aria-pressed', ss.allOn ? 'true' : 'false');
    sa.textContent = ss.allOn ? 'Slideshow on' : (ss.anyOn ? 'Slideshow partly on' : 'Slideshow off');
    const ha = $('#holdAll');
    ha.setAttribute('aria-pressed', ss.allHeld ? 'true' : 'false');
    ha.textContent = ss.allHeld ? 'All held' : 'Hold all';
    const wv = $('#windowVisuals');
    const visualsOnly = !!(s.video && s.video.windowVisuals);
    wv.setAttribute('aria-pressed', visualsOnly ? 'true' : 'false');
    // Room lights: lit when on; a mark when on but not streaming (connecting, not paired, lost), the reason on hover.
    const lt = $('#lights');
    const L = (s.video && s.video.lights) || {};
    const trouble = L.on && L.state && L.state !== 'streaming';
    lt.disabled = !L.available;
    lt.setAttribute('aria-pressed', L.on ? 'true' : 'false');
    lt.textContent = trouble ? (L.state === 'connecting' ? 'Lights …' : 'Lights ⚠') : 'Lights';
    lt.title = !L.available ? 'Room lights: not in this instance (a test instance needs --lights)'
      : 'Room lights (Nanoleaf): ' + (L.on ? (L.state === 'streaming'
        ? `streaming to ${L.device} (${L.panels} panels, ${Math.round(L.hz || 0)}/s)` : `${L.state}${L.message ? ': ' + L.message : ''}`)
        : 'off') + '. The panels follow the visuals (not the camera, dancers or text). Also in the View menu. Saved to settings.json (reforce.Lights.Enabled)';

    updateStats(s);
    const pf = s.perf;
    const hist = $('#perfHist');
    if (hist) {
      if (pf && pf.hist && pf.hist.length) {
        // Compact frame-time histogram (max(cpu, gpu) per frame): one bar per bin, red past 1.5x budget.
        const peak = Math.max(1, ...pf.hist);
        const bars = '▁▂▃▄▅▆▇█';
        hist.replaceChildren(...pf.hist.map((c, i) => {
          const span = document.createElement('span');
          span.textContent = c ? bars[Math.min(7, Math.floor((7 * Math.sqrt(c)) / Math.sqrt(peak)))] : ' ';
          const lo = i ? pf.histEdges[i - 1] : 0;
          const hi = i < pf.histEdges.length ? pf.histEdges[i] : Infinity;
          span.title = `${lo.toFixed(1)}–${hi === Infinity ? '∞' : hi.toFixed(1)} ms: ${c} frames`;
          if (lo >= 1.5 * pf.budget - 0.01) span.className = 'over';
          return span;
        }));
        hist.title = `frame work time (max of CPU and GPU), budget ${Number(pf.budget).toFixed(1)} ms` +
          (pf.lastHitch ? `\nlast hitch: ${pf.lastHitch}` : '');
        hist.hidden = false;
      } else {
        hist.hidden = true;
      }
    }

    updateMeters(s.audio, true);

    const log = s.log || [];
    const lsig = log.length ? log[log.length - 1] + log.length : '';
    const ol = $('#log');
    if (ol.dataset.sig !== lsig) {
      ol.dataset.sig = lsig;
      ol.replaceChildren(...log.slice().reverse().map((line) => {
        const li = document.createElement('li');
        li.textContent = line;
        return li;
      }));
    }
  }

  // ------------------------------------------------------------ tabs (phone)
  function setupTabs() {
    const tabs = $('#tabs');
    let active = store.get('reforce.tab');
    const TABS = [...MAIN, 'milkdrop'];
    const rootOf = (k) => (k === 'milkdrop' ? $('#milkCard') : views.get(k).root);
    if (!TABS.includes(active)) active = MAIN[0];
    const activate = (key) => {
      store.set('reforce.tab', key);
      for (const b of tabs.children) b.setAttribute('aria-selected', b.dataset.key === key ? 'true' : 'false');
      for (const k of TABS) rootOf(k).classList.toggle('active', k === key);
    };
    for (const key of TABS) {
      const b = document.createElement('button');
      b.dataset.key = key;
      b.setAttribute('role', 'tab');
      b.setAttribute('aria-controls', key === 'milkdrop' ? 'milkCard' : `panel-${key}`);
      b.textContent = key === 'milkdrop' ? 'MilkDrop' : TITLES[key];
      b.addEventListener('click', () => activate(key));
      tabs.append(b);
    }
    activate(active);
    // The top bar and the favorites bar stay at the top while scrolling (both sticky); the phone tabs stick below
    // them. Their heights follow resizes and favorites wrapping onto more lines.
    const bar = $('.bar'), favs = $('#favs'), say = $('#sayForm');
    const setBarH = () => {
      const root = document.documentElement.style;
      root.setProperty('--barh', `${bar.offsetHeight}px`);
      root.setProperty('--favh', `${favs ? favs.offsetHeight : 0}px`);
      root.setProperty('--sayh', `${say ? say.offsetHeight : 0}px`);
    };
    setBarH();
    window.addEventListener('resize', setBarH);
    if (window.ResizeObserver) {
      const ro = new ResizeObserver(setBarH);
      ro.observe(bar);
      if (favs) ro.observe(favs);
      if (say) ro.observe(say);
    }
  }

  // ------------------------------------------------------------ video (Phase 5F)
  const vset = (key, value) => post({ action: 'videoset', key, value });
  // Beat offset nudge (top bar): local value while clicking, then the engine's.
  let boValue = 0, boEditUntil = 0;
  const boShow = () => { $('#boVal').textContent = `${boValue >= 0 ? '+' : ''}${boValue} ms`; };
  const boSend = throttle(() => vset('beatoffset', String(boValue)), 150);
  const boNudge = (d) => {
    boValue = Math.max(-200, Math.min(500, boValue + d));
    boEditUntil = Date.now() + 1500;
    boShow();
    boSend();
  };
  $('#boMinus').addEventListener('click', (e) => boNudge(e.shiftKey ? -1 : -5));
  $('#boPlus').addEventListener('click', (e) => boNudge(e.shiftKey ? 1 : 5));
  $('#boVal').addEventListener('dblclick', () => boNudge(-boValue));
  // Sync test flash (not saved): the button shows the engine's state.
  $('#boFlash').addEventListener('click', () => {
    const on = $('#boFlash').getAttribute('aria-pressed') !== 'true';
    $('#boFlash').setAttribute('aria-pressed', String(on));
    $('#boAudioFlash').setAttribute('aria-pressed', 'false');
    vset('beatflash', on ? 'on' : 'off');
  });
  // The audio sync test flash (on the kicks heard; not saved): one flash at a time.
  $('#boAudioFlash').addEventListener('click', () => {
    const on = $('#boAudioFlash').getAttribute('aria-pressed') !== 'true';
    $('#boAudioFlash').setAttribute('aria-pressed', String(on));
    $('#boFlash').setAttribute('aria-pressed', 'false');
    vset('beatflash', on ? 'audio' : 'off');
  });
  function updateBeatOffset(v) {
    if (v && typeof v.beatFlash === 'boolean') {
      $('#boFlash').setAttribute('aria-pressed', String(v.beatFlash && !v.audioFlash));
      $('#boAudioFlash').setAttribute('aria-pressed', String(v.beatFlash && !!v.audioFlash));
    }
    if (!v || !Number.isFinite(Number(v.beatOffsetMs)) || Date.now() < boEditUntil) return;
    boValue = Math.round(Number(v.beatOffsetMs));
    boShow();
  }
  const vEditing = new Set();  // inputs the user is dragging: state updates leave them alone
  let cameraPerm = 'ask';      // from /api/video: ask | waiting | granted | denied | unavailable
  let vSourcesAt = 0;          // last /api/video fetch (refreshed while a camera waits for permission)

  // A video-card control from the state, unless the user is on it right now; its "<id>Val" label too.
  function setVal(id, value, fmt) {
    const input = $('#' + id);
    if (vEditing.has(input) || document.activeElement === input) return;
    input.value = value;
    const label = $('#' + id + 'Val');
    if (label && fmt) label.textContent = fmt(value);
  }

  // A source picker: option groups [label, items, text(item)] (items with .source; our own Syphon output disabled),
  // the previous pick kept when it is still there. Returns false when there is nothing to pick.
  function fillSources(sel, groups, emptyText, keep) {
    sel.textContent = '';
    for (const [label, items, text] of groups) {
      if (!items || !items.length) continue;
      const g = document.createElement('optgroup');
      g.label = label;
      for (const it of items) {
        const o = new Option(text(it), it.source);
        if (it.self) { o.disabled = true; o.textContent += ' (our own output)'; }
        g.append(o);
      }
      sel.append(g);
    }
    const any = sel.options.length > 0;
    if (!any) sel.append(Object.assign(new Option(emptyText, ''), { disabled: true }));
    if ([...sel.options].some((o) => o.value === keep && !o.disabled)) sel.value = keep;
    return any;
  }

  function updateCameraHint(error) {
    const denied = cameraPerm === 'denied' || /camera access denied/.test(error || '');
    const hint = $('#vCamera');
    hint.hidden = !(denied || cameraPerm === 'unavailable');
    $('#vCameraLink').hidden = !denied;
    $('#vCameraText').textContent = cameraPerm === 'unavailable'
      ? 'This reforce.app was built without a camera usage description: reinstall it (scripts/install-app.sh). '
      : 'Camera access is off for reforce. Turn it on, then pick the camera again. ';
  }

  // Camera backdrop (docs/backdrop.md): cameras first, then Syphon servers and movie files.
  function fillBackdropSources(v, camNote) {
    const sel = $('#bdSource');
    if (!sel) return;
    const cur = state && state.video && state.video.backdrop ? state.video.backdrop.spec : '';
    // Cameras by name, not unique id: a USB camera's id changes with the port it is plugged into.
    const cams = (v.cameras || []).map((c) => ({ ...c, source: 'camera:' + c.name }));
    const any = fillSources(sel, [['Cameras' + camNote, cams, (c) => c.name], ['Syphon', v.syphon, (x) => x.display],
                                  ['Files', v.files, (f) => f.id]],
                            'No cameras, Syphon servers or movies', sel.value || cur || store.get('reforce.backdropSource') || '');
    $('#bdStart').disabled = !any;
  }

  async function loadVideoSources() {
    const sel = $('#vSource');
    try {
      const r = await fetch(api('/api/video'));
      if (!r.ok) return;
      const v = await r.json();
      vSourcesAt = performance.now();
      cameraPerm = v.cameraPermission || 'ask';
      updateCameraHint(state && state.video ? state.video.error : '');
      const camNote = { denied: ' (access denied: System Settings › Privacy & Security › Camera)',
        waiting: ' (waiting for permission…)', unavailable: ' (unavailable: reinstall reforce.app)' }[cameraPerm] || '';
      fillSources(sel, [['Files', v.files, (f) => f.id], ['Cameras' + camNote, v.cameras, (c) => c.name],
                        ['Syphon', v.syphon, (x) => x.display]],
                  'No sources (Sprite package movies, reforce.VideoDir, cameras, Syphon)',
                  sel.value || store.get('reforce.videoSource') || '');
      fillBackdropSources(v, camNote);
    } catch { /* not connected */ }
  }

  // Page scrolling does not get caught on the scene lists (Peter, 2026-11-12):
  // while you are scrolling the page, a list that slides under the pointer does
  // not take the wheel. A list scrolls once you pause about half a second with
  // the pointer on it, or move the pointer onto it on purpose.
  const SCROLL_GRACE_MS = 500;
  function setupScrollIntent() {
    let lastPageWheel = -1e9;
    let intent = null;  // the list the pointer was really moved onto
    document.addEventListener('mousemove', (e) => {
      if (!e.movementX && !e.movementY) return;  // synthetic moves while content scrolls under the pointer
      intent = e.target.closest ? e.target.closest('.list') : null;
    }, { passive: true });
    document.addEventListener('wheel', (e) => {
      if (e.ctrlKey) return;  // pinch zoom
      const now = performance.now();
      const list = e.target.closest ? e.target.closest('.list') : null;
      const scrollable = list && list.scrollHeight > list.clientHeight + 1;
      if (!scrollable) {
        lastPageWheel = now;
        intent = null;  // scrolling the page from elsewhere: a list must be pointed at again
        return;
      }
      if (list === intent || now - lastPageWheel > SCROLL_GRACE_MS) return;  // the list scrolls
      e.preventDefault();
      const unit = e.deltaMode === 1 ? 16 : e.deltaMode === 2 ? window.innerHeight : 1;
      window.scrollBy(0, e.deltaY * unit);
      lastPageWheel = now;
    }, { passive: false, capture: true });
  }

  // MilkDrop preset browser (MilkDrop card, Browse and review): go through the presets, show each in reforce, pass or
  // fail it (/api/milkdrop/decision -> screen/decisions.json; Pick from "my passes" plays only the passes).
  function setupMilkBrowser(milk) {
    const wrap = $('#mdBrowse'), listEl = $('#mdbList'), show = $('#mdbShow'), search = $('#mdbSearch'), order = $('#mdbOrder');
    const strip = $('#mdbStrip'), autoPlay = $('#mdbAutoPlay');
    const PAGE = 100;
    let presets = [], view = [], limit = PAGE, selRel = '', loading = false;
    // Shuffled order (Peter 2026-12-17: "browse the 'to review' scenes more randomly"): a random key a preset, kept
    // until Shuffle, so passing and failing never reorder the list.
    let shuffleKey = [];
    const reshuffle = () => { shuffleKey = presets.map(() => Math.random()); };
    const shuffleBtn = $('#mdbShuffle');
    show.value = store.get('reforce.mdbShow') || 'todo';
    order.value = store.get('reforce.mdbOrder') || 'folder';
    autoPlay.checked = store.get('reforce.mdbAutoPlay') !== 'off';
    rememberOpen(wrap, 'reforce.mdbOpen');
    if (store.get('reforce.mdbOpen') === null) wrap.open = true;  // open until closed once
    const stem = (rel) => rel.slice(rel.lastIndexOf('/') + 1);
    const folder = (rel) => (rel.includes('/') ? rel.slice(0, rel.lastIndexOf('/')) : '');
    const screenedIn = (p) => !p.verdict || p.verdict === 'pass';
    const fits = {
      todo: (p) => !p.decision && screenedIn(p),
      keep: (p) => p.decision === 'keep',
      reject: (p) => p.decision === 'reject',
      all: () => true,
      screenfail: (p) => !screenedIn(p),
    };
    function counts() {
      let todo = 0, keep = 0, reject = 0;
      for (const p of presets) {
        if (p.decision === 'keep') keep++;
        else if (p.decision === 'reject') reject++;
        else if (screenedIn(p)) todo++;
      }
      setText($('#mdbCount'), presets.length ? `· ${keep} passed · ${reject} failed · ${todo} to review` : '');
    }
    function filtered() {
      const fit = fits[show.value] || fits.todo;
      const words = search.value.trim().toLowerCase().split(/\s+/).filter(Boolean);
      const out = [];
      presets.forEach((p, i) => {
        if (!fit(p)) return;
        const name = p.rel.toLowerCase();
        if (words.every((w) => name.includes(w))) out.push(i);
      });
      // Picked by others first: by group, then Geiss's rating (4 before 3), then folder order.
      const rating = (p) => parseFloat((p.source || '').split(' ')[1]) || 0;
      if (order.value === 'picks')
        out.sort((a, b) => (presets[a].tier || 99) - (presets[b].tier || 99) || rating(presets[b]) - rating(presets[a]) || a - b);
      if (order.value === 'shuffle') out.sort((a, b) => shuffleKey[a] - shuffleKey[b]);
      return out;
    }
    function row(i) {
      const p = presets[i];
      const li = document.createElement('li');
      li.dataset.i = i;
      const th = document.createElement('span');
      th.className = 'th';
      if (p.thumb) {
        const img = document.createElement('img');
        img.loading = 'lazy';
        img.alt = '';
        img.src = api(`/api/milkdrop/thumb?f=${encodeURIComponent(p.thumb)}`);
        th.append(img);
      }
      const tx = document.createElement('span');
      tx.className = 'tx';
      const nm = document.createElement('span');
      nm.className = 'nm';
      nm.textContent = stem(p.rel);
      const sub = document.createElement('span');
      sub.className = 'sub';
      const bits = [];
      if (p.tier) bits.push(p.tier <= 2 ? `★ ${p.source}` : p.source);
      bits.push(folder(p.rel) || '(top)');
      if (p.verdict && p.verdict !== 'pass') bits.push(`screening: ${p.verdict}`);
      if (p.warnings) bits.push(p.warnings.replace(/,/g, ', '));
      if (p.noKey) bits.push('no camera key');
      sub.textContent = bits.join(' · ');
      tx.append(nm, sub);
      const mark = document.createElement('span');
      mark.className = 'mark ' + (p.decision || '');
      mark.textContent = p.decision === 'keep' ? '✓' : p.decision === 'reject' ? '✗' : '';
      li.append(th, tx, mark);
      if (p.rel === selRel) li.classList.add('sel');
      return li;
    }
    function render() {
      view = filtered();
      counts();
      const frag = document.createDocumentFragment();
      for (const i of view.slice(0, limit)) frag.append(row(i));
      if (view.length > limit) {
        const more = document.createElement('li');
        more.className = 'more';
        more.textContent = `Show more (${view.length - limit} left)`;
        frag.append(more);
      }
      if (!view.length) {
        const none = document.createElement('li');
        none.className = 'more';
        none.textContent = !presets.length ? (loading ? 'Reading the presets…' : 'No presets found') : 'None here';
        frag.append(none);
      }
      listEl.replaceChildren(frag);
      updateStrip();
    }
    function updateStrip() {
      const p = presets.find((x) => x.rel === selRel);
      if (p && p.thumb) {
        strip.src = api(`/api/milkdrop/thumb?f=${encodeURIComponent(p.thumb)}`);
        strip.hidden = false;
      } else strip.hidden = true;
    }
    async function load() {
      if (loading) return;
      loading = true;
      render();
      try {
        const r = await fetch(api('/api/milkdrop/presets'));
        const j = await r.json();
        if (!r.ok) throw new Error(j.error || `HTTP ${r.status}`);
        presets = (j.presets || []).map(([rel, verdict, warnings, decision, thumb, tier, source, noKey]) => ({ rel, verdict, warnings, decision, thumb, tier, source, noKey }));
        if (shuffleKey.length !== presets.length) reshuffle();
      } catch (e) { toast(`Presets: ${e.message || 'not connected to reforce'}`); }
      loading = false;
      render();
    }
    const showNow = debounce((rel) => milk('review', rel), 120);  // holding a key down shows where it stops
    function select(pos, play = autoPlay.checked) {
      if (!view.length) { selRel = ''; updateStrip(); return; }
      pos = Math.max(0, Math.min(view.length - 1, pos));
      if (pos >= limit) { limit = Math.ceil((pos + 1) / PAGE) * PAGE; render(); }
      selRel = presets[view[pos]].rel;
      for (const li of listEl.querySelectorAll('li.sel')) li.classList.remove('sel');
      const li = listEl.children[pos];
      if (li) { li.classList.add('sel'); li.scrollIntoView({ block: 'nearest' }); }
      updateStrip();
      if (play) showNow(selRel);
    }
    const selPos = () => view.findIndex((i) => presets[i].rel === selRel);
    async function decide(decision) {
      const pos = selPos();
      if (pos < 0) { toast('Pick a preset in the list first'); return; }
      const p = presets[view[pos]];
      try {
        const r = await fetch(api('/api/milkdrop/decision'), {
          method: 'POST',
          headers: { 'Content-Type': 'application/json' },
          body: JSON.stringify({ rel: p.rel, decision }),
        });
        if (!r.ok) { let m = `HTTP ${r.status}`; try { m = (await r.json()).error || m; } catch { /* */ } toast(m); return; }
      } catch { toast('Not connected to reforce'); return; }
      p.decision = decision;
      const stays = (fits[show.value] || fits.todo)(p);
      render();
      // On to the next: in a view the preset left, the next one moved up into its place.
      select(stays && decision ? pos + 1 : pos);
    }
    listEl.addEventListener('click', (e) => {
      const li = e.target.closest('li');
      if (!li) return;
      if (li.classList.contains('more')) { if (view.length > limit) { limit += PAGE; render(); } return; }
      listEl.focus();
      select(view.indexOf(Number(li.dataset.i)), true);
    });
    listEl.addEventListener('keydown', (e) => {
      if (e.metaKey || e.ctrlKey || e.altKey) return;
      const k = e.key.toLowerCase();
      const pos = selPos();
      if (k === 'arrowdown' || k === 'j') select(pos < 0 ? 0 : pos + 1);
      else if (k === 'arrowup' || k === 'k') select(pos < 0 ? 0 : pos - 1);
      else if (k === 'p' || k === '1') decide('keep');
      else if (k === 'f' || k === '3') decide('reject');
      else if (k === '0' || k === 'backspace') decide('');
      else if (k === 'enter' || k === ' ') { if (selRel) milk('review', selRel); }
      else return;
      e.preventDefault();
    });
    $('#mdbPass').addEventListener('click', () => decide('keep'));
    $('#mdbFail').addEventListener('click', () => decide('reject'));
    $('#mdbClear').addEventListener('click', () => decide(''));
    show.addEventListener('change', () => { store.set('reforce.mdbShow', show.value); limit = PAGE; render(); });
    order.addEventListener('change', () => {
      store.set('reforce.mdbOrder', order.value);
      shuffleBtn.hidden = order.value !== 'shuffle';
      limit = PAGE;
      render();
    });
    shuffleBtn.hidden = order.value !== 'shuffle';
    shuffleBtn.addEventListener('click', () => {
      reshuffle();
      limit = PAGE;
      render();
      listEl.scrollTop = 0;
      select(0);
    });
    search.addEventListener('input', debounce(() => { limit = PAGE; render(); }, 150));
    autoPlay.addEventListener('change', () => store.set('reforce.mdbAutoPlay', autoPlay.checked ? 'on' : 'off'));
    wrap.addEventListener('toggle', () => { if (wrap.open) load(); });
    if (wrap.open) load();
  }

  function setupVideo() {
    const sel = $('#vSource');
    sel.addEventListener('change', () => store.set('reforce.videoSource', sel.value));
    $('#vRefresh').addEventListener('click', loadVideoSources);
    $('#bdRefresh').addEventListener('click', loadVideoSources);
    const play = (target) => () => {
      if (!sel.value) { toast('Pick a video source first'); return; }
      post({ action: 'video', target, source: sel.value });
    };
    $('#vPlayLayer').addEventListener('click', play('layer'));
    // The Video layer section opens on demand (most sets never use it); remembered per browser.
    rememberOpen($('#videoWrap'), 'reforce.videoOpen');
    $('#vStopLayer').addEventListener('click', () => post({ action: 'videostop', target: 'layer' }));
    // On the Movie sprites card (buildLayer), which is left out when there are no movie sprites.
    $('#vHoldSprites')?.addEventListener('click', () => post({ action: 'videohold' }));
    $('#vBeatSync')?.addEventListener('change', (e) => vset('beatsync', e.target.checked));
    $('#vSpriteColor')?.addEventListener('change', (e) => vset('spritecolor', e.target.checked ? 'over' : 'off'));
    rememberOpen($('#vMore'), 'reforce.videoMoreOpen');
    rememberOpen($('#syphonWrap'), 'reforce.syphonOpen');
    // MilkDrop presets (app/MilkLayer)
    rememberOpen($('#mdSettings'), 'reforce.milkSettingsOpen');
    const milk = (op, value) => post({ command: value === undefined ? `milkdrop:${op}` : `milkdrop:${op}:${value}` });
    $('#mdPrev').addEventListener('click', () => milk('prev'));
    $('#mdNext').addEventListener('click', () => milk('next'));
    $('#mdRandom').addEventListener('click', () => milk('random'));
    $('#mdOff').addEventListener('click', () => milk('off'));
    const mdPlay = () => {
      const name = $('#mdName').value.trim();
      if (!name) { toast('Type part of a preset name first'); return; }
      milk('play', name);
    };
    $('#mdPlay').addEventListener('click', mdPlay);
    $('#mdName').addEventListener('keydown', (e) => { if (e.key === 'Enter') mdPlay(); });
    setupMilkBrowser(milk);
    $('#mdNoKey').addEventListener('change', async (e) => {
      const rel = (lastMilk && lastMilk.rel) || '';
      if (!rel) { e.target.checked = false; return; }
      mdNoKeyBusy = true;
      try {
        const r = await fetch(api('/api/milkdrop/keying'), {
          method: 'POST',
          headers: { 'Content-Type': 'application/json' },
          body: JSON.stringify({ rel, key: !e.target.checked }),
        });
        if (!r.ok) { let m = `HTTP ${r.status}`; try { m = (await r.json()).error || m; } catch { /* */ } toast(m); }
      } catch { toast('Not connected to reforce'); }
      mdNoKeyBusy = false;
      $('#mdKeyMore').open = false;  // edited on purpose: closed again
    });
    const mdSlider = (id, op, fmt) => {
      const input = $('#' + id);
      const label = $('#' + id + 'Val');
      const send = throttle(() => milk(op, Number(input.value)), 80);
      input.addEventListener('input', () => { vEditing.add(input); if (label) label.textContent = fmt(Number(input.value)); send(); });
      input.addEventListener('change', () => { vEditing.delete(input); milk(op, Number(input.value)); });
    };
    mdSlider('mdOpacity', 'opacity', pct);
    mdSlider('mdFadeSec', 'fade', fmtSec);
    mdSlider('mdAuto', 'auto', fmtSpan);
    mdSlider('mdEvery', 'every', fmtSpan);
    mdSlider('mdFor', 'for', fmtSpan);
    const fmtBeats = (b) => (b > 0 ? `${b} beat${b === 1 ? '' : 's'}` : 'off (seconds)');
    mdSlider('mdFadeBeats', 'fadebeats', fmtBeats);
    rememberOpen($('#mdChoices'), 'reforce.milkChoicesOpen');
    for (const [id, op] of [['mdPick', 'pick'], ['mdSync', 'sync'], ['mdManualSync', 'manualsync'], ['mdOnDrop', 'ondrop'], ['mdTransition', 'transition'], ['mdKey', 'key'], ['mdBody', 'body'], ['mdHue', 'hue'], ['mdHalfPixel', 'halfpixel'],
                            ['mdBlurRange', 'blurrange'], ['mdPrecision', 'precision'], ['mdWaveAlpha', 'wavealpha'],
                            ['mdNoiseVol', 'noisevol'], ['mdWrap', 'wrap'],
                            ['mdDots', 'dots'], ['mdVectors', 'vectors'], ['mdWaveModes', 'wavemodes'], ['mdMath', 'math'], ['mdClock', 'clock'],
                            ['mdAudio', 'audio'], ['mdCode', 'code'], ['mdNanReset', 'nanreset'], ['mdDecay', 'decay'], ['mdMesh', 'mesh'],
                            ['mdEdges', 'edges'], ['mdWaves', 'waves'], ['mdColors', 'colors'], ['mdVol', 'vol']])
      $('#' + id).addEventListener('change', (e) => milk(op, e.target.value));
    $('#vSyphonAlpha').addEventListener('change', (e) => vset('syphonalpha', e.target.checked));
    const slider = (id, key, fmt) => {
      const input = $('#' + id);
      const label = $('#' + id + 'Val');
      const send = throttle(() => vset(key, Number(input.value)), 80);
      input.addEventListener('input', () => { vEditing.add(input); if (label) label.textContent = fmt(Number(input.value)); send(); });
      input.addEventListener('change', () => { vEditing.delete(input); vset(key, Number(input.value)); });
    };
    const num = (x) => x.toFixed(2);
    slider('vOpacity', 'opacity', pct);
    slider('vXfade', 'crossfade', fmtSec);
    slider('vThreshold', 'threshold', num);
    slider('vTolerance', 'tolerance', num);
    slider('vSoftness', 'softness', num);
    slider('vRate', 'rate', (x) => x.toFixed(2) + '×');
    slider('vKeySim', 'keysimilarity', fmtInt);
    slider('vKeySmooth', 'keysmoothness', fmtInt);
    // Room lights (docs/lights.md)
    rememberOpen($('#ltWrap'), 'reforce.lightsOpen');
    slider('ltBrightness', 'lightsbrightness', pct);
    slider('ltSaturation', 'lightssaturation', (x) => x.toFixed(2) + '×');
    slider('ltFloor', 'lightsfloor', pct);
    slider('ltSmoothing', 'lightssmoothing', fmtSec);
    $('#ltOn').addEventListener('click', () => {
      const L = (state && state.video && state.video.lights) || {};
      vset('lights', !L.on);
    });
    $('#ltPair').addEventListener('click', () => {
      const L = (state && state.video && state.video.lights) || {};
      vset('lightspair', L.state === 'pairing' ? 'cancel' : 'start');
    });
    for (const [id, key] of [['vBlend', 'blend'], ['vOrder', 'order'], ['vFit', 'fit'], ['vKey', 'key']])
      $('#' + id).addEventListener('change', (e) => vset(key, e.target.value));
    $('#vKeyColor').addEventListener('change', (e) => vset('keycolor', e.target.value));
    $('#vLoop').addEventListener('change', (e) => vset('loop', e.target.checked));
    $('#vSyphon').addEventListener('change', (e) => vset('syphon', e.target.checked));
    // Camera backdrop
    const bdSel = $('#bdSource');
    bdSel.addEventListener('change', () => store.set('reforce.backdropSource', bdSel.value));
    $('#bdStart').addEventListener('click', () => {
      if (!bdSel.value) { toast('Pick a camera first'); return; }
      vset('backdrop', bdSel.value);
    });
    $('#bdStop').addEventListener('click', () => vset('backdrop', 'off'));
    $('#bdMirror').addEventListener('change', (e) => vset('backdropmirror', e.target.checked));
    $('#bdFit').addEventListener('change', (e) => vset('backdropfit', e.target.value));
    slider('bdOpacity', 'backdropopacity', pct);
    // Body tracking (docs/body.md)
    const bset = (key, value) => vset('body' + key, value);
    $('#bodyTrack').addEventListener('change', (e) => bset('track', e.target.checked));
    $('#bodyShow').addEventListener('change', (e) => bset('show', e.target.checked));
    $('#bodySync').addEventListener('change', (e) => bset('sync', e.target.checked));
    $('#bodyQuality').addEventListener('change', (e) => bset('quality', e.target.value));
    $('#bodyBurn').addEventListener('change', (e) => bset('burn', e.target.value));
    slider('bodyFront', 'bodyfront', pct);
    slider('bodyTrails', 'bodytrails', pct);
    slider('bodyTrailWidth', 'bodytrailwidth', (x) => Math.round(x) + ' px');
    slider('bodyBurnAmount', 'bodyburnamount', pct);
    rememberOpen($('#bodyWrap'), 'reforce.bodyOpen');
    rememberOpen($('#bdWrap'), 'reforce.backdropOpen');
    loadVideoSources();
  }

  function updateBody(v) {
    const b = v.body;
    if (!b) return;
    const backdrop = v.backdrop && v.backdrop.on;
    const status = $('#bodyStatus');
    const seen = b.running && b.presence > 0.5;
    status.textContent = !b.track ? 'off' : !backdrop ? 'no backdrop' : !b.running ? 'starting' : seen ? 'person' : 'nobody';
    status.className = 'chip status' + (seen ? ' on' : '');
    setText($('#bodySummary'), !b.track ? 'off' : !backdrop ? 'on: needs the camera backdrop' : seen ? 'on: tracking' : 'on');
    // Green while on and working (tracking the backdrop), like the camera backdrop and room lights; not only with a person seen.
    $('#bodySummary').classList.toggle('on', !!(b.track && backdrop));
    let meta;
    if (!backdrop) meta = 'Tracks the camera backdrop: turn that on first.';
    else if (!b.track) meta = 'Tick Track to follow the person on the backdrop.';
    else if (!b.running || (!b.fps && !b.mask)) meta = 'Starting (Vision loads its models, about a second)…';
    else {
      const who = !seen ? 'nobody in view' : b.poseMs > 0 ? `person · ${b.joints} of 19 joints` : 'person';
      const vision = `silhouette ${(b.maskMs || 0).toFixed(1)} ms` + (b.poseMs > 0 ? ` · pose ${b.poseMs.toFixed(1)} ms` : '');
      meta = `${who} · tracking ${Math.round(b.fps)} of ${Math.round(b.camFps || 0)} camera fps · ${vision}`;
    }
    setText($('#bodyMeta'), meta);
    $('#bodyTrack').checked = !!b.track;
    $('#bodyShow').checked = !!b.show;
    $('#bodySync').checked = b.sync !== false;
    setVal('bodyQuality', b.quality);
    setVal('bodyBurn', b.burn);
    setVal('bodyFront', b.front, pct);
    setVal('bodyTrails', b.trails, pct);
    setVal('bodyTrailWidth', b.trailWidth, (x) => Math.round(x) + ' px');
    setVal('bodyBurnAmount', b.burnAmount, pct);
    const err = $('#bodyError');
    err.hidden = !b.error;
    err.textContent = b.error || '';
  }

  function updateBackdrop(v) {
    const b = v.backdrop;
    if (!b) return;
    const showing = b.on && !!b.source && (b.level === undefined || b.level > 0);
    const label = b.pending ? `opening ${b.pending}…` : b.source || (b.on ? b.spec : '');
    const status = $('#bdStatus');
    status.textContent = b.waiting ? 'waiting…' : b.pending ? 'opening…' : showing ? 'on' : b.on ? 'starting' : b.source ? 'fading out' : 'off';
    status.className = 'chip status' + (showing ? ' on' : '');
    setText($('#bdSummary'), b.on ? `on: ${b.source || b.pending || b.spec}` : 'off');
    $('#bdSummary').classList.toggle('on', showing);
    setText($('#bdNow'), label || '–');
    const meta = [];
    if (b.width) meta.push(`${b.width}×${b.height}`);
    if (b.waiting) meta.push(`⏳ ${b.waiting}`);
    setText($('#bdMeta'), meta.join(' · '));
    setVal('bdOpacity', b.opacity, pct);
    setVal('bdFit', b.fit);
    $('#bdMirror').checked = !!b.mirror;
    const err = $('#bdError');
    const e = /^backdrop:/.test(v.error || '') ? v.error : '';
    err.hidden = !e;
    err.textContent = e;
  }

  // ------------------------------------------------------------ room lights (docs/lights.md)
  let ltSig = '';
  // The panels as they hang (Nanoleaf layout: y up; a triangle points up at 0°, down at 60°), filled with the colors
  // last sent. Built once per layout, recolored from the live events.
  function drawLightsPreview(L) {
    const svg = $('#ltPreview');
    const lay = L.layout || [];
    const sig = `${L.side}|${lay.join(',')}`;
    if (sig !== ltSig) {
      ltSig = sig;
      const ns = 'http://www.w3.org/2000/svg';
      const R = (L.side || 150) / Math.sqrt(3);
      const polys = [];
      let x0 = Infinity, x1 = -Infinity, y0 = Infinity, y1 = -Infinity;
      for (let i = 0; i + 2 < lay.length; i += 3) {
        const [x, y, o] = [lay[i], lay[i + 1], lay[i + 2]];
        const pts = [0, 1, 2].map((k) => {
          const a = ((90 + o + k * 120) * Math.PI) / 180;
          const px = x + R * 0.93 * Math.cos(a), py = y + R * 0.93 * Math.sin(a);
          x0 = Math.min(x0, px); x1 = Math.max(x1, px); y0 = Math.min(y0, py); y1 = Math.max(y1, py);
          return [px, py];
        });
        polys.push(pts);
      }
      svg.replaceChildren();
      if (!polys.length) { svg.hidden = true; return; }
      svg.hidden = false;
      const pad = 8;
      svg.setAttribute('viewBox', `${x0 - pad} ${-y1 - pad} ${x1 - x0 + 2 * pad} ${y1 - y0 + 2 * pad}`);
      for (const pts of polys) {
        const p = document.createElementNS(ns, 'polygon');
        p.setAttribute('points', pts.map(([px, py]) => `${px.toFixed(1)},${(-py).toFixed(1)}`).join(' '));
        p.setAttribute('fill', '#000');
        svg.appendChild(p);
      }
    }
    const c = L.on && L.state === 'streaming' ? (L.colors || '') : '';
    const polys = svg.children;
    for (let i = 0; i < polys.length; i++) {
      const hex = c.length >= (i + 1) * 6 ? '#' + c.slice(i * 6, i * 6 + 6) : '#000000';
      if (polys[i].getAttribute('fill') !== hex) polys[i].setAttribute('fill', hex);
    }
  }

  function updateLights(v) {
    const L = v.lights;
    if (!L) return;
    $('#lightsCard').hidden = !L.available && !L.on;
    const streaming = L.on && L.state === 'streaming';
    const status = $('#ltStatus');
    status.textContent = !L.available ? 'not here' : L.state === 'pairing' ? 'pairing…' : streaming ? (L.pulsing ? 'on · pulse' : 'on')
      : L.on ? (L.state === 'connecting' ? 'connecting…' : L.state) : 'off';
    status.className = 'chip status' + (streaming ? ' on' : '');
    setText($('#ltSummary'), streaming ? `on: ${L.device}` : L.on ? L.state : 'off');
    $('#ltSummary').classList.toggle('on', streaming);
    setText($('#ltNow'), L.device ? `${L.device}` : L.available ? 'Nanoleaf panels' : 'Not in this instance (a test instance needs --lights)');
    const meta = [];
    if (L.panels) meta.push(`${L.panels} panels`);
    if (streaming && L.hz) meta.push(`${Math.round(L.hz)} updates/s`);
    if (streaming && L.pulse > 0) meta.push(L.pulsing ? 'pulsing on the beat' : 'pulse waits for a confident beat');
    setText($('#ltMeta'), meta.join(' · '));
    const on = $('#ltOn');
    on.disabled = !L.available;
    on.textContent = L.on ? 'Turn off' : 'Turn on';
    on.classList.toggle('primary', !L.on);
    const pair = $('#ltPair');
    pair.disabled = !L.available;
    pair.textContent = L.state === 'pairing' ? 'Cancel pairing' : 'Pair…';
    const hint = $('#ltHint');
    const msg = L.message || '';
    hint.hidden = !msg || streaming;
    hint.textContent = msg;
    setVal('ltBrightness', L.brightness, pct);
    setVal('ltSaturation', L.saturation, (x) => x.toFixed(2) + '×');
    setVal('ltFloor', L.floor, pct);
    setVal('ltSmoothing', L.smoothing, fmtSec);
    drawLightsPreview(L);
  }

  let lastMilk = null, mdNoKeyBusy = false;
  function updateMilk(m) {
    if (!m) return;
    lastMilk = m;
    const status = !m.available ? 'unavailable' : m.loading ? 'loading…' : m.crossfade >= 0 ? 'crossfade' : m.on ? 'on' : 'off';
    setText($('#mdStatus'), status);
    $('#mdStatus').className = 'chip status' + (m.on ? ' on' : '');
    setText($('#mdNow'), m.preset ? m.preset : m.loading ? `loading ${m.loading}…` : '–');
    const meta = [];
    if (m.folder) meta.push(m.folder);
    if (m.loading && m.preset) meta.push(`next: ${m.loading}`);
    meta.push(m.presets >= 0 ? `${m.presets} presets` : 'presets not read yet');
    if (m.passed >= 0) meta.push(m.pick === 'mine' && m.mine > 0 ? `playing your ${m.mine} pass${m.mine === 1 ? '' : 'es'}` : m.pick === 'all' ? 'playing all' : `${m.passed} screened in`);
    if (m.on && m.nextIn >= 0) meta.push(`auto in ${fmtSec(m.nextIn)}`);
    setText($('#mdMeta'), meta.join(' · '));
    setScale($('#mdFade'), 'X', m.crossfade >= 0 ? m.crossfade : 0);
    setVal('mdOpacity', m.opacity, pct);
    setVal('mdFadeSec', m.fade, fmtSec);
    setVal('mdAuto', m.auto, fmtSpan);
    if (m.every !== undefined) setVal('mdEvery', m.every, fmtSpan);
    if (m.for !== undefined) setVal('mdFor', m.for, fmtSpan);
    const show = !(m.every > 0) ? (m.directed ? `slideshow: on, ${fmtSpan(Math.max(1, Math.round(m.showEndsIn)))} left` : '')
      : m.directed ? `slideshow: on, ${fmtSpan(Math.max(1, Math.round(m.showEndsIn)))} left`
      : m.showWaits ? `slideshow: due, waiting (${m.showWaits === 'needs 10 passes' ? `pass 10 presets first, you have ${m.mine || 0}` : m.showWaits})`
      : m.on ? 'slideshow: waits while MilkDrop is on by hand'
      : m.showNextIn >= 0 ? `slideshow: next in ${fmtSpan(Math.max(1, Math.round(m.showNextIn)))}` : '';
    setText($('#mdShowMeta'), show);
    setVal('mdFadeBeats', m.fadeBeats, (b) => (b > 0 ? `${b} beat${b === 1 ? '' : 's'}` : 'off (seconds)'));
    const pickVal = (id, v) => { const el = $('#' + id); if (document.activeElement !== el && v !== undefined) el.value = v; };
    pickVal('mdPick', m.pick);
    pickVal('mdSync', m.sync);
    pickVal('mdManualSync', m.manualSync);
    pickVal('mdOnDrop', m.onDrop);
    pickVal('mdTransition', m.transition);
    pickVal('mdKey', m.key);
    pickVal('mdBody', m.body);
    {
      const nk = $('#mdNoKey');
      nk.disabled = !m.rel;
      if (!mdNoKeyBusy) nk.checked = !!m.noKey;
      nk.closest('label').classList.toggle('dim', m.key === 'off');
      setText($('#mdKeyState'), !m.rel ? '–' : m.key === 'off' ? 'solid (key off for all)' : m.noKey ? 'solid (no camera key)' : 'keyed');
    }
    pickVal('mdHue', m.hue);
    pickVal('mdHalfPixel', m.halfPixel ? 'on' : 'off');
    pickVal('mdBlurRange', m.blurRange);
    pickVal('mdPrecision', m.precision);
    pickVal('mdWaveAlpha', m.waveAlpha);
    pickVal('mdNoiseVol', m.noiseVolume);
    pickVal('mdWrap', m.wrap);
    pickVal('mdDots', m.dots);
    pickVal('mdVectors', m.vectors);
    pickVal('mdMath', m.math);
    pickVal('mdClock', m.clock);
    pickVal('mdWaveModes', m.waveModes);
    pickVal('mdAudio', m.audio);
    pickVal('mdCode', m.code);
    pickVal('mdNanReset', m.nanReset === false ? 'off' : 'on');
    pickVal('mdDecay', m.decay);
    pickVal('mdMesh', m.mesh);
    pickVal('mdEdges', m.edges);
    pickVal('mdWaves', m.waves);
    pickVal('mdColors', m.colors);
    pickVal('mdVol', m.vol);
    const prob = $('#mdProblem');
    prob.hidden = !m.problem;
    setText(prob, m.problem || '');
  }

  function updateVideo(v) {
    if (!v) return;
    updateLights(v);
    updateBackdrop(v);
    updateBody(v);
    updateBeatOffset(v);
    const status = $('#vStatus');
    status.textContent = v.waiting && !v.active ? 'waiting…' : v.pending ? 'opening…' : v.crossfade >= 0 ? 'crossfade' : v.active ? 'on' : 'off';
    const waiting = $('#vWaiting');
    waiting.hidden = !v.waiting;
    waiting.textContent = v.waiting ? `⏳ ${v.waiting}` : '';
    // A camera waiting for (or just refused) permission: refresh the source
    // list now and then so the permission state shown stays current.
    const camState = /camera permission|camera access/.test((v.waiting || '') + (v.error || ''));
    if (camState && performance.now() - vSourcesAt > 3000) loadVideoSources();
    status.className = 'chip status' + (v.active ? ' on' : '');
    // Summary line of the closed Video layer section: whether something plays on the layer.
    setText($('#vSummary'), v.active || v.pending || v.incoming
      ? `on: ${v.incoming || v.source || v.pending}` : v.waiting ? 'waiting…' : 'off');
    $('#vSummary').classList.toggle('on', !!v.active);
    $('#vNow').textContent = v.incoming ? `${v.source || '–'} → ${v.incoming}` : (v.source || (v.pending ? `opening ${v.pending}…` : '–'));
    const meta = [];
    if (v.width) meta.push(`${v.width}×${v.height}`);
    if (v.fps) meta.push(`${v.fps.toFixed(2)} fps`);
    if (v.decodeMsAvg) meta.push(`decode ${v.decodeMsAvg.toFixed(2)} ms (max ${v.decodeMsMax.toFixed(1)})`);
    if (v.dropped) meta.push(`${v.dropped} dropped`);
    if (v.sprites && v.sprites.length) meta.push(`sprites: ${v.sprites.join(', ')}`);
    const hold = $('#vHoldSprites');
    if (hold) {
      hold.disabled = !(v.sprites && v.sprites.length) || !!v.spritesHeld;
      setText(hold, v.spritesHeld ? '⟳ Looping until stopped' : '⟳ Loop until stopped');
    }
    $('#vMeta').textContent = meta.join(' · ');
    setScale($('#vFade'), 'X', v.crossfade >= 0 ? v.crossfade : 0);
    setVal('vOpacity', v.opacity, pct);
    if (v.keySimilarity !== undefined) setVal('vKeySim', v.keySimilarity, fmtInt);
    if (v.keySmoothness !== undefined) setVal('vKeySmooth', v.keySmoothness, fmtInt);
    $('#vSyphonAlpha').checked = !!v.syphonAlpha;
    {
      // Syphon output card: its status and the closed fold's line.
      const backdrop = !!(v.backdrop && v.backdrop.on);
      const sy = !v.syphonAlpha ? 'opaque' : backdrop ? 'alpha on (opaque while the backdrop is on)' : 'alpha on';
      setText($('#syStatus'), v.syphonAlpha ? 'alpha' : 'opaque');
      $('#syStatus').className = 'chip status' + (v.syphonAlpha ? ' on' : '');
      setText($('#sySummary'), sy);
      $('#sySummary').classList.toggle('on', !!v.syphonAlpha && !backdrop);
    }
    setVal('vXfade', v.crossfadeSeconds, fmtSec);
    setVal('vThreshold', v.threshold, (x) => x.toFixed(2));
    setVal('vTolerance', v.tolerance, (x) => x.toFixed(2));
    setVal('vSoftness', v.softness, (x) => x.toFixed(2));
    setVal('vRate', v.rate, (x) => x.toFixed(2) + '×');
    setVal('vBlend', v.blend);
    setVal('vOrder', v.order);
    setVal('vFit', v.fit);
    setVal('vKey', v.key);
    setVal('vKeyColor', v.keyColor);
    $('#vLoop').checked = v.loop;
    if ($('#vBeatSync')) $('#vBeatSync').checked = !!v.beatSync;
    if ($('#vSpriteColor')) $('#vSpriteColor').checked = v.spriteColor === 'over';
    const clock = v.beatSource === 'none' ? 'no beat clock'
      : `${v.beatSource === 'link' ? 'Link' : 'audio'}${v.beatBpm ? ' ' + v.beatBpm.toFixed(1) : ''}${v.beatConfident ? '' : ' (not locked)'}`;
    if ($('#vBeatClock')) setText($('#vBeatClock'), clock);
    $('#vSyphon').checked = v.syphon;
    for (const el of document.querySelectorAll('.vkey-luma')) el.hidden = v.key !== 'luma';
    for (const el of document.querySelectorAll('.vkey-chroma')) el.hidden = v.key !== 'chroma';
    for (const el of document.querySelectorAll('.vkey-any')) el.hidden = v.key === 'none';
    const err = $('#vError');
    err.hidden = !v.error;
    err.textContent = v.error || '';
    updateCameraHint(v.error);
  }


  // ------------------------------------------------------------ look
  // Rendering-quality choices (engine/Look.hpp; PLAN "Fidelity choices").
  // tag: 'gf' = matches G-Force, 'ok' = reforce / precise.
  const LOOK = [
    { id: 'thinlines', title: 'Thin lines & dots', setting: 'reforce.ThinLines', values: [
      { v: 'gforce', label: 'G-Force', tag: 'gf', tagText: 'G-Force',
        note: 'Snapped to pixels like G-Force: a thin line is one hard pixel row, small dots are 1-px boxes; crisp, but they step and shimmer as they move.' },
      { v: 'smooth', label: 'Smooth', tag: 'ok', tagText: 'reforce',
        note: 'Antialiased round dots and sub-pixel lines with G-Force’s brightness: smoother motion, softer edges.' },
    ] },
    { id: 'intensity', title: 'Trail buffer', setting: 'reforce.Intensity', values: [
      { v: 'gforce', label: '8-bit', tag: 'gf', tagText: 'G-Force',
        note: '8-bit like G-Force: slow zooms “stick”, gradients band and trails fade out in visible steps.' },
      { v: 'hq', label: '16-bit float', tag: 'ok', tagText: 'precise',
        note: 'No banding or sticking: slow zooms keep moving, glows stay smooth; trail length can differ slightly.' },
    ] },
    { id: 'flowrounding', title: 'Flow resampling', setting: 'reforce.FlowRounding', values: [
      { v: 'fixed16', label: '1/16 px, truncate', tag: 'gf', tagText: 'G-Force',
        note: 'G-Force’s integer bilinear (1/16-px weights, truncated): trails a little darker and shorter.' },
      { v: 'nearest', label: 'Float, nearest', tag: 'ok', tagText: 'precise',
        note: 'Float bilinear, rounded to nearest: trails a little brighter and longer, no downward drift.' },
    ], advanced: [
      { v: 'floor', label: 'float + truncate', note: 'Float bilinear, truncated to the 8-bit level (experiment).' },
      { v: 'point', label: 'point + truncate', note: 'Nearest-pixel sampling, truncated: blocky, jittery flow (experiment).' },
      { v: 'fixed256', label: '1/256 px, truncate', note: 'Like G-Force but with finer 1/256-px weights (experiment).' },
    ] },
    { id: 'flowprecision', title: 'FlowField math', setting: 'reforce.FlowPrecision', rebuild: true, values: [
      { v: 'double', label: 'Double', tag: 'ok', tagText: 'reforce',
        note: 'Double precision. Over all 352 fields float32 measured as a wash, so expect no visible change.' },
      { v: 'float32', label: 'Float32', tag: '', tagText: 'G-Force?',
        note: 'Single precision, a guess at G-Force’s math; differences are tiny (Nebula 0.58 → 0.55).' },
    ] },
    { id: 'aa', title: 'Line antialiasing', setting: 'WaveShape.AntiAlias', values: [
      { v: 'on', label: 'On', tag: 'gf', tagText: 'G-Force default',
        note: 'Antialiased line edges (G-Force’s default, WaveShape.AntiAlias = 1).' },
      { v: 'off', label: 'Off', tag: '', tagText: '',
        note: 'Hard, aliased line edges (WaveShape.AntiAlias = 0).' },
    ] },
    { id: 'edges', title: 'Line edges in color', setting: 'reforce.LineEdges', values: [
      { v: 'gforce', label: 'G-Force', tag: 'gf', tagText: 'G-Force',
        note: 'Antialiased edges are in-between intensities, which the ColorMap paints in whatever colors lie between: on a map that isn’t a smooth ramp, multi-colored fringes along lines (as G-Force).' },
      { v: 'color', label: 'Color', tag: 'ok', tagText: 'reforce',
        note: 'On screen, a fresh line edge blends the line’s color with the color under it, so edges stay clean on any ColorMap. The flow and trails are unchanged (trails still fade through the map’s colors). Needs Line antialiasing on; live.' },
    ] },
    { id: 'supersample', title: 'Supersampling', setting: 'reforce.Supersample', values: [
      { v: '1x', label: '1x', tag: 'gf', tagText: 'G-Force',
        note: 'Render at the output size.' },
      { v: '2x', label: '2x', tag: 'ok', tagText: 'reforce',
        note: 'Render everything at twice the width and height, color it, then average down to the output size: clean edges everywhere, trails included, for about 4x the GPU work. Applies the next time reforce starts: choose 2x, then Save as default and restart.' },
    ] },
    { id: 'linescale', title: 'Line width scaling', setting: 'reforce.LineScale', values: [
      { v: 'gforce', label: 'G-Force', tag: 'gf', tagText: 'G-Force',
        note: 'Line width from G-Force’s frame size. G-Force draws frames above ~5.2 MP (e.g. Retina full screen) at half size, so lines jump thicker there.' },
      { v: 'frame', label: 'Frame size', tag: 'ok', tagText: 'reforce',
        note: 'Line width from reforce’s real frame size: consistent at every size; about 14% thinner than G-Force in Retina full screen, identical below ~5.2 MP.' },
    ] },
    { id: 'sprites', title: 'Sprites and the flow', setting: 'reforce.SpriteLayering', values: [
      { v: 'gforce', label: 'Overlay', tag: 'gf', tagText: 'G-Force',
        note: 'Like G-Force (probe #40): sprites sit on top of the picture, half-way lighten, no trails; the flow keeps running underneath. Sprites with their own Pen still stamp into the flow.' },
      { v: 'melt', label: 'Melt', tag: '', tagText: 'reforce classic',
        note: 'reforce’s original look: sprites are stamped into the flow, so they melt and stream with the FlowField and wipe the trails under them.' },
      { v: 'trails', label: 'Overlay + trails', tag: 'ok', tagText: 'reforce',
        note: 'The G-Force overlay, plus the bright parts of the image fed softly into the flow (reforce.SpriteTrails, default 0.35): crisp sprite, glowing trails, nothing wiped.' },
    ] },
  ];
  // Same as engine::lookPreset.
  // Every LOOK id: the chip compares them all, so one missing here never matches ("custom" forever).
  const LOOK_PRESETS = {
    gforce: { thinlines: 'gforce', intensity: 'gforce', flowrounding: 'fixed16', flowprecision: 'double', aa: 'on', edges: 'gforce', supersample: '1x', linescale: 'gforce', sprites: 'gforce' },
    right: { thinlines: 'smooth', intensity: 'hq', flowrounding: 'nearest', flowprecision: 'double', aa: 'on', edges: 'gforce', supersample: '1x', linescale: 'frame', sprites: 'gforce' },
  };
  const lookViews = new Map();
  const lookPost = (body) => post(Object.assign({ action: 'look' }, body));
  const lookLabel = (def, v) => {
    const x = def.values.concat(def.advanced || []).find((o) => o.v === v);
    return x ? x.label : v;
  };

  function setupLook() {
    const rows = $('#lookRows');
    for (const def of LOOK) {
      const row = document.createElement('div');
      row.className = 'look-row';
      const h = document.createElement('h3');
      h.textContent = def.title;
      const sm = document.createElement('small');
      sm.textContent = def.setting;
      h.append(sm);
      const seg = document.createElement('div');
      seg.className = 'seg';
      const buttons = new Map();
      for (const o of def.values) {
        const b = document.createElement('button');
        b.className = 'toggle';
        b.setAttribute('aria-pressed', 'false');
        b.textContent = o.label;
        if (o.tagText) {
          const i = document.createElement('i');
          i.className = o.tag;
          i.textContent = o.tagText;
          b.append(i);
        }
        b.title = o.note;
        b.addEventListener('click', () => lookPost({ key: def.id, value: o.v }));
        seg.append(b);
        buttons.set(o.v, b);
      }
      let adv = null;
      if (def.advanced) {
        adv = document.createElement('select');
        adv.setAttribute('aria-label', def.title + ': other modes');
        const none = document.createElement('option');
        none.value = '';
        none.textContent = 'other…';
        adv.append(none);
        for (const o of def.advanced) {
          const opt = document.createElement('option');
          opt.value = o.v;
          opt.textContent = o.label;
          adv.append(opt);
        }
        adv.addEventListener('change', () => { if (adv.value) lookPost({ key: def.id, value: adv.value }); });
        seg.append(adv);
      }
      const note = document.createElement('p');
      note.className = 'note';
      const extra = document.createElement('p');
      extra.className = 'note';
      extra.hidden = true;
      const foot = document.createElement('div');
      foot.className = 'foot';
      const saved = document.createElement('span');
      saved.className = 'saved';
      const save = document.createElement('button');
      save.textContent = 'Save as default';
      save.addEventListener('click', () => lookPost({ op: 'save', key: def.id }));
      const reset = document.createElement('button');
      reset.textContent = 'Reset';
      reset.title = 'Back to the saved value';
      reset.addEventListener('click', () => lookPost({ op: 'reset', key: def.id }));
      foot.append(saved, save, reset);
      let rebuild = null;
      if (def.rebuild) {
        rebuild = document.createElement('button');
        rebuild.textContent = 'Rebuild field now';
        rebuild.title = 'Quick transition to the current FlowField, rebuilt with this precision';
        rebuild.addEventListener('click', () => {
          const ls = stateLayer('flowfield');
          if (ls && ls.current) post({ layer: 'flowfield', action: 'switch', config: ls.current });
        });
        foot.append(rebuild);
      }
      row.append(h, seg, note, extra, foot);
      rows.append(row);
      lookViews.set(def.id, { def, row, buttons, adv, note, extra, saved, save, reset, rebuild });
    }
    rememberOpen($('#lookWrap'), 'reforce.lookOpen');  // collapsed unless opened
    $('#lookAB').addEventListener('click', () => lookPost({ op: 'ab' }));
    $('#lookGForce').addEventListener('click', () => lookPost({ op: 'preset', value: 'gforce' }));
    $('#lookRight').addEventListener('click', () => lookPost({ op: 'preset', value: 'right' }));
    $('#lookSaveAll').addEventListener('click', () => lookPost({ op: 'save' }));
    $('#lookResetAll').addEventListener('click', () => lookPost({ op: 'reset' }));
    document.addEventListener('keydown', (e) => {
      if (e.key !== 'b' || e.metaKey || e.ctrlKey || e.altKey || e.repeat) return;
      const t = e.target;
      if (t && (t.isContentEditable || /^(INPUT|SELECT|TEXTAREA)$/.test(t.tagName))) return;
      if ($('#look').hidden || $('#review').open) return;
      e.preventDefault();
      lookPost({ op: 'ab' });
    });
  }

  function updateLook(l) {
    const section = $('#look');
    section.hidden = !l;
    if (!l) return;
    const chip = $('#lookSlot');
    const same = (a, b) => LOOK.every((d) => a[d.id] === b[d.id]);
    const which = same(l.current, LOOK_PRESETS.gforce) ? 'G-Force exact' : same(l.current, LOOK_PRESETS.right) ? 'Done right' : 'custom';
    const slotText = (l.slot ? `slot ${l.slot} · ` : '') + which;
    chip.textContent = slotText;
    chip.className = 'chip status' + (l.slot ? ' on' : '');
    const note = $('#lookSummary');
    note.textContent = slotText;
    note.className = 'vsum-note' + (l.slot ? ' on' : '');
    const differs = new Set(l.differs || []);
    for (const [id, v] of lookViews) {
      const cur = l.current[id];
      for (const [val, b] of v.buttons) b.setAttribute('aria-pressed', String(val === cur));
      if (v.adv) {
        const inAdv = v.def.advanced.some((o) => o.v === cur);
        v.adv.value = inAdv ? cur : '';
        v.adv.classList.toggle('active', inAdv);
      }
      const o = v.def.values.concat(v.def.advanced || []).find((x) => x.v === cur);
      v.note.textContent = o ? o.note : cur;
      let extra = '';
      if (id === 'flowrounding' && l.current.intensity === 'hq') extra = 'Has no effect while the trail buffer is 16-bit float (hq).';
      if (id === 'flowprecision') {
        extra = l.fieldPrecision && l.fieldPrecision !== cur
          ? `Applies from the next FlowField build; the field shown was built in ${l.fieldPrecision}.`
          : 'Applies from the next FlowField build (switch or slideshow).';
      }
      v.extra.textContent = extra;
      v.extra.hidden = !extra;
      if (v.rebuild) v.rebuild.hidden = !(l.fieldPrecision && l.fieldPrecision !== cur);
      const d = differs.has(id);
      v.row.classList.toggle('differs', d);
      v.saved.textContent = d ? `differs from saved (${lookLabel(v.def, l.saved[id])})` : 'same as saved';
      v.save.disabled = !d;
      v.reset.disabled = !d;
    }
    $('#lookSaveAll').disabled = differs.size === 0;
    $('#lookResetAll').disabled = differs.size === 0;
  }

  // ------------------------------------------------------------ rhythm (PLAN 5O)
  // Phrase strip, phrase-start buttons, quantize choices and kick zoom; commands go out as beatset.
  const bset = (key, value) => post({ action: 'beatset', key, value: value === undefined ? '' : value });
  const rhEditing = {};
  // An on/off toggle button sent as beatset (shown at once; the next full state confirms it).
  // The last drops fired live, with ✗ / ✓ / ? for tools/drop_review (beatset dropverdict ID=...). Rebuilt only when
  // the drops or their verdicts change (so a button is not replaced under the pointer); the "ago" times every update.
  let recentDropsSig = '';
  const dropAgo = (epoch) => {
    const s = Math.max(0, Date.now() / 1000 - epoch);
    return s < 60 ? `${Math.round(s)} s ago` : s < 3600 ? `${Math.round(s / 60)} min ago` : `${Math.round(s / 3600)} h ago`;
  };
  // The list comes with full states only; its "ago" times run on here (tickCountdowns).
  function tickDropAges() {
    for (const el of document.querySelectorAll('#rhDropList .rd-ago')) setText(el, dropAgo(+el.dataset.epoch));
  }
  function renderRecentDrops(list) {
    const ul = $('#rhDropList');
    const mmss = (t) => `${Math.floor(t / 60)}:${(t % 60).toFixed(1).padStart(4, '0')}`;
    const ago = dropAgo;
    const sig = list.map((d) => d.id + ':' + d.verdict).join(',');
    if (sig !== recentDropsSig) {
      recentDropsSig = sig;
      ul.textContent = '';
      for (const d of list) {
        const li = document.createElement('li');
        li.className = d.verdict ? 'v-' + d.verdict : '';
        const known = d.title && d.position >= 0;
        const pos = document.createElement('span'); pos.className = 'rd-pos';
        pos.textContent = known ? mmss(d.position) : '–';
        const song = document.createElement('span'); song.className = 'rd-song';
        song.textContent = known ? `${d.artist} – ${d.title}` : 'no song known (needs rkbx_link)';
        song.title = song.textContent;
        const when = document.createElement('span'); when.className = 'rd-ago'; when.dataset.epoch = d.epoch;
        when.textContent = ago(d.epoch);
        li.append(pos, song, when);
        if (d.verdict) {
          const v = document.createElement('span'); v.className = 'rd-v';
          v.textContent = { false: 'not a drop', right: 'right', maybe: 'maybe' }[d.verdict] || d.verdict;
          li.append(v);
        }
        if (known)
          for (const [v, label, tip] of [['false', '✗', 'Not a drop'], ['right', '✓', 'A real drop'], ['maybe', '?', 'Not sure']]) {
            const b = document.createElement('button');
            b.textContent = label;
            b.dataset.v = v;
            b.title = tip + (d.verdict === v ? ' (click again to take it back)' : '');
            b.setAttribute('aria-pressed', String(d.verdict === v));
            b.addEventListener('click', () => bset('dropverdict', `${d.id}=${d.verdict === v ? 'clear' : v}`));
            li.append(b);
          }
        ul.append(li);
      }
    } else {
      tickDropAges();
    }
  }
  // ♥ Good mix (favorites bar): what the last press saved, for GM_FRESH s with Undo, then this session's count.
  const GM_FRESH = 12;
  let goodMixes = [];
  let gmNote = { text: '', epoch: 0 };
  let gmSig = '';
  function renderGoodMixStatus() {
    const el = $('#favGmStatus');
    const last = goodMixes[0];
    const kept = goodMixes.filter((m) => !m.undone);
    const now = Date.now() / 1000;
    const fresh = last && now - last.epoch < GM_FRESH;
    const note = gmNote.text && now - gmNote.epoch < GM_FRESH && (!last || gmNote.epoch > last.epoch) ? gmNote.text : '';
    const sig = (last ? last.id + ':' + last.undone : '') + ':' + kept.length + ':' + fresh + ':' + note;
    if (sig === gmSig) return;
    gmSig = sig;
    el.textContent = '';
    el.className = 'fav-gm-status';
    el.title = kept.map((m) => new Date(m.epoch * 1000).toLocaleTimeString([], { hour: '2-digit', minute: '2-digit' }) + '  ' + m.text).join('\n');
    const text = (t) => {
      const e = document.createElement('span');
      e.className = 'gm-text';
      e.textContent = t;
      el.append(e);
    };
    if (note) {
      el.classList.add('bad');
      text(note);
      el.title = note;
    } else if (fresh) {
      el.classList.add('fresh');
      text(last.undone ? `taken back: ${last.text}` : `✓ ${last.text}`);
      if (!last.undone) {
        const b = document.createElement('button');
        b.type = 'button';
        b.textContent = 'Undo';
        b.title = 'Take this good mix back (an undo line is added to the file)';
        b.addEventListener('click', () => bset('goodmixundo', last.id));
        el.append(b);
      }
    } else if (kept.length) {
      text(`${kept.length} good mix${kept.length === 1 ? '' : 'es'} this session`);
    }
  }
  // Guests' hearts (favorites bar ♡): the count since the list was last opened (kept in this browser), and the list.
  const HEARTS_SEEN = 'reforce.heartsSeen';
  let hearts = [];
  let heartsSig = '';
  const heartsSeen = () => +(localStorage.getItem(HEARTS_SEEN) || 0);
  function renderHearts() {
    const seen = heartsSeen();
    const fresh = hearts.filter((h) => h.last > seen).reduce((n, h) => n + h.count, 0);
    const btn = $('#favHearts');
    setText(btn, fresh ? `♥ ${fresh} new` : '♡');
    btn.classList.toggle('new', fresh > 0);
    const box = $('#heartsList');
    if (box.hidden) return;
    const sig = hearts.map((h) => h.first + ':' + h.count).join(',');
    if (sig === heartsSig) return;
    heartsSig = sig;
    const ol = $('#heartsRows');
    ol.textContent = '';
    if (!hearts.length) {
      const li = document.createElement('li');
      li.textContent = 'No hearts yet.';
      ol.append(li);
    }
    let day = '';
    for (const h of hearts) {
      const d = new Date(h.first * 1000);
      const dayText = d.toLocaleDateString([], { weekday: 'short', month: 'short', day: 'numeric' });
      if (dayText !== day) {
        day = dayText;
        const li = document.createElement('li');
        li.className = 'day';
        li.textContent = dayText;
        ol.append(li);
      }
      const li = document.createElement('li');
      if (h.last > heartsShownSeen) li.className = 'new';
      const span = (cls, text, title) => {
        const e = document.createElement('span');
        e.className = cls;
        e.textContent = text;
        if (title) e.title = title;
        return e;
      };
      const kind = h.gems === h.count ? 'gems' : h.gems === 0 ? 'soap' : 'gems and soap';
      li.append(
        span('hl-time', d.toLocaleTimeString([], { hour: '2-digit', minute: '2-digit' })),
        span('hl-who', (h.name || 'a guest') + (h.vip ? ' ★' : ''), h.vip ? 'VIP' : ''),
        span('hl-n', `♥ ×${h.count}`, `${h.count} heart${h.count === 1 ? '' : 's'} (${kind})`),
        span('hl-song', h.title ? `${h.artist} – ${h.title}` : '', h.title ? `playing: ${h.artist} – ${h.title}` : ''));
      ol.append(li);
    }
  }
  // What counted as seen when the list was opened: rows newer than that stay marked new while it is open.
  let heartsShownSeen = 0;
  function setupMarks() {
    $('#favGoodMix').addEventListener('click', () => bset('goodmix'));
    const box = $('#heartsList');
    const show = (on) => {
      box.hidden = !on;
      $('#favHearts').setAttribute('aria-expanded', String(on));
      heartsSig = '';
      if (on) {
        heartsShownSeen = heartsSeen();
        if (hearts.length) localStorage.setItem(HEARTS_SEEN, String(Math.max(...hearts.map((h) => h.last))));
      }
      renderHearts();
    };
    $('#favHearts').addEventListener('click', () => show(box.hidden));
    $('#heartsClose').addEventListener('click', () => show(false));
  }
  function beatToggle(el, key) {
    el.addEventListener('click', () => {
      const on = el.getAttribute('aria-pressed') !== 'true';
      el.setAttribute('aria-pressed', String(on));
      bset(key, on ? 'on' : 'off');
    });
  }
  // A Rhythm / Dancers slider: its <b> label follows while dragging; sent (beatset, saved) on release. State updates
  // leave it alone for 1.5 s after it was touched (beatSliderShow).
  function beatSlider(el, labelId, key, fmt) {
    const mark = () => { rhEditing[el.id] = Date.now() + 1500; };
    el.addEventListener('pointerdown', mark);
    el.addEventListener('input', () => { mark(); setText($('#' + labelId), fmt(Number(el.value))); });
    el.addEventListener('change', () => { mark(); bset(key, el.value); });
    el.dataset.fmt = labelId;
    el._fmt = fmt;
  }
  function beatSliderShow(id, v) {
    const el = $('#' + id);
    if (!el || v === undefined || (rhEditing[id] && Date.now() < rhEditing[id])) return;
    el.value = String(v);
    setText($('#' + el.dataset.fmt), el._fmt(Number(v)));
  }
  function setupRhythm() {
    rememberOpen($('#rhythmWrap'), 'reforce.rhythmOpen');  // collapsed unless opened
    rememberOpen($('#npWrap'), 'reforce.nowPlayingOpen');
    rememberOpen($('#lyWrap'), 'reforce.lyricsOpen');
    $('#rhNow').addEventListener('click', () => bset('phrasenow'));
    $('#rhEarlier').addEventListener('click', () => bset('phrasenudge', '-1'));
    $('#rhLater').addEventListener('click', () => bset('phrasenudge', '1'));
    beatToggle($('#rhAuto'), 'phraseauto');
    $('#rhBars').addEventListener('change', (e) => bset('phrasebars', e.target.value));
    beatToggle($('#rhDecks'), 'phrasedecks');
    beatToggle($('#rhNp'), 'nowplaying');
    beatToggle($('#rhLy'), 'lyrics');
    beatToggle($('#rhLyReviewed'), 'lyricsreviewed');
    $('#rhLyPosition').addEventListener('change', (e) => bset('lyricsposition', e.target.value));
    $('#rhNpCorner').addEventListener('change', (e) => bset('nowplayingcorner', e.target.value));
    beatToggle($('#rhDropSwitch'), 'dropswitch');
    for (const [id, key] of [['rhQuantize', 'quantize'], ['rhQuantizeManual', 'quantizemanual'],
                             ['rhQuantizeSpawn', 'quantizespawn']])
      $('#' + id).addEventListener('change', (e) => bset(key, e.target.value));
    const sliders = [
      ['rhZoom', 'rhZoomVal', 'kickzoom', (v) => (v * 100).toFixed(2) + ' %'],
      ['rhRot', 'rhRotVal', 'kickrotate', (v) => v.toFixed(2) + '°'],
      ['rhDecay', 'rhDecayVal', 'kickdecay', (v) => v.toFixed(0) + ' ms'],
      ['rhNpSize', 'rhNpSizeVal', 'nowplayingsize', (v) => v.toFixed(0) + ' %'],
      ['rhNpSwitch', 'rhNpSwitchVal', 'nowplayingswitch', (v) => v.toFixed(1).replace(/\.0$/, '') + ' s'],
      ['rhNpShadow', 'rhNpShadowVal', 'nowplayingshadow', (v) => Math.round(v * 100) + ' %'],
      ['rhNpShadowFrom', 'rhNpShadowFromVal', 'nowplayingshadowfrom', (v) => v.toFixed(2)],
      ['rhLySize', 'rhLySizeVal', 'lyricssize', (v) => v.toFixed(0) + ' %'],
      ['rhLyOffset', 'rhLyOffsetVal', 'lyricsoffset', (v) => (v > 0 ? '+' : '') + v.toFixed(0) + ' ms'],
      ['saySize', 'saySizeVal', 'saysize', (v) => v.toFixed(0) + ' %'],
    ];
    for (const [id, lbl, key, fmt] of sliders) beatSlider($('#' + id), lbl, key, fmt);
    setupSay();
  }
  // Messages to the guests (docs/say.md): beatset say (not saved), saystyle / saytime / saysize (saved).
  const SAY_QUICK = ['Welcome! 👋', 'Thanks for coming! 💖', 'Join the dance floor: djpeterhenry.com/dance',
    'Send a heart 💖', 'One more song!', 'Requests? Type them in the chat'];
  function setupSay() {
    rememberOpen($('#sayWrap'), 'reforce.sayOpen');
    const text = $('#sayText');
    const show = (msg) => { if (msg.trim()) bset('say', msg.trim()); };
    $('#sayForm').addEventListener('submit', (e) => { e.preventDefault(); show(text.value); });
    text.addEventListener('keydown', (e) => {
      if (e.key === 'Escape') { e.preventDefault(); bset('say', ''); }
    });
    $('#sayClear').addEventListener('click', () => bset('say', ''));
    $('#sayStyle').addEventListener('change', (e) => bset('saystyle', e.target.value));
    $('#sayTime').addEventListener('change', (e) => bset('saytime', e.target.value));
    const quick = $('#sayQuick');
    const list = $('#sayQuickList');  // the quick messages offered in the bar's text box too
    for (const q of SAY_QUICK) {
      const o = document.createElement('option');
      o.value = q;
      list.appendChild(o);
      const b = document.createElement('button');
      b.type = 'button';
      b.textContent = q;
      b.addEventListener('click', () => { text.value = q; show(q); });
      quick.appendChild(b);
    }
  }
  // ------------------------------------------------------------ dancers (PLAN 5P)
  // Floor, lighting, size and outline go out as beatset (saved to settings.json); the live list shows who
  // is dancing what.
  // The dance styles (engine/DanceMoves Style; the mocap genres, Peter 2026-11-21), in order.
  // [key, label, the "Random <Style>" dancer file that makes a new dancer of that style].
  const DANCE_STYLES = [['house', 'house', 'Random House'], ['pop', 'pop', 'Random Pop'], ['lock', 'lock', 'Random Lock'],
    ['break', 'break', 'Random Break'], ['disco', 'disco', 'Random Disco'], ['stomp', 'stomp', 'Random Stomp'],
    ['hiphop', 'hip-hop', 'Random Hip-Hop'], ['jazz', 'jazz', 'Random Jazz'], ['ballet', 'ballet', 'Random Ballet']];
  // The Toons card's Each toon: one toggle per cutout (folder names; a few known ones get friendlier labels).
  const TOON_LABELS = { dog: 'Dog', bungirl: 'Bun girl', greenkid: 'Green kid',
    stiffkid: 'Stiff kid', twinA: 'Twin A', twinB: 'Twin B', bow: 'Bow girl', blanket: 'Blanket kid', curly: 'Curly girl',
    piano: 'Pianist' };
  const toonLabel = (n) => TOON_LABELS[n] || (n.charAt(0).toUpperCase() + n.slice(1).replace(/([a-z])([A-Z])/g, '$1 $2'));
  // A performer with more than one loop (the dog: strumming, or the guitar stood on the floor) gets one toggle and a
  // loop picker: either loop, never both.
  const TOON_LOOPS = { dog: 'Strumming', dogstand: 'Guitar stood' };
  const loopLabel = (n) => TOON_LOOPS[n] || toonLabel(n);
  let toonEachKey = '';
  function showToonEach(names, performers, on) {
    const grid = $('#dnToonEach');
    if (!grid) return;
    const key = names.join(',') + '|' + performers.join(',');
    const who = (i) => performers[i] || names[i];
    if (key !== toonEachKey) {
      toonEachKey = key;
      grid.replaceChildren();
      if (!names.length) grid.append(Object.assign(document.createElement('span'), { className: 'muted', textContent: 'No cutouts found' }));
      const groups = new Map();
      names.forEach((n, i) => {
        if (!groups.has(who(i))) groups.set(who(i), []);
        groups.get(who(i)).push(n);
      });
      for (const [p, loops] of groups) {
        // The performer's own loop first (the one the gang brings).
        loops.sort((x, y) => (x === p ? -1 : y === p ? 1 : x.localeCompare(y)));
        const b = Object.assign(document.createElement('button'), { className: 'toggle', textContent: toonLabel(p),
          title: `Bring ${toonLabel(p)} on, or send them off (beatset toonflat ${loops[0]} | -${loops[0]})` });
        b.dataset.toon = p;
        b.setAttribute('aria-pressed', 'false');
        let pick = null;
        if (loops.length > 1) {
          pick = document.createElement('select');
          pick.className = 'toon-loop';
          pick.title = `Which of ${toonLabel(p)}'s loops: the one shown swaps at once if they are out`;
          for (const n of loops) pick.append(new Option(loopLabel(n), n));
          pick.addEventListener('change', () => {
            if (b.getAttribute('aria-pressed') === 'true') bset('toonflat', pick.value);
          });
        }
        b.addEventListener('click', () => {
          const out = b.getAttribute('aria-pressed') === 'true';
          b.setAttribute('aria-pressed', String(!out));
          const loop = pick ? pick.value : loops[0];
          if (out) for (const n of loops) bset('toonflat', '-' + n);
          else bset('toonflat', loop);
        });
        b._loops = loops;
        b._pick = pick;
        if (pick) {
          const cell = document.createElement('div');
          cell.className = 'toon-cell';
          cell.append(b, pick);
          grid.append(cell);
        } else {
          grid.append(b);
        }
      }
    }
    for (const b of grid.querySelectorAll('button[data-toon]')) {
      const live = b._loops.find((n) => on.includes(n));
      b.setAttribute('aria-pressed', String(!!live));
      if (live && b._pick && document.activeElement !== b._pick) b._pick.value = live;
    }
  }
  function setupDancerControls(after) {
    const box = document.createElement('div');
    box.className = 'dance';
    box.innerHTML = `
      <div class="dn-sec">
        <span>Stage</span>
        <div class="dn-grid">
          <button class="toggle" id="dnQr" aria-pressed="false" title="A QR code to the guest page (djpeterhenry.com/dance) in the upper left corner, the address over it, so viewers can scan it from the stream and join the dance floor (below now playing when that is in the upper left too). Saved to settings.json (reforce.Guests.Qr; beatset guestqr)">QR code</button>
        </div>
        <div class="rh-grid">
          <label class="field" title="How many generated dancers may be on stage at once (0-32; 0: none, the floor is the stream guests' alone). Stream guests don't count: they come and go regardless. A new one sends the oldest generated dancer off; lowering it sends the oldest off waving. With a crowd the camera pulls back to fit everyone. Saved to settings.json (reforce.Dancer.MaxLive).">
            <span>Max dancers <b id="dnMaxVal">5</b></span><input type="range" id="dnMax" min="0" max="32" step="1"></label>
        </div>
        <span class="dn-guest-status" id="dnGuestStatus"></span>
      </div>
      </div>
      <details class="dn-more" id="dnHeartsFold">
        <summary title="What a guest's heart looks like, and the heart meter that fills with them">Guests' hearts, heart meter</summary>
      <div class="dn-sec" id="dnHeartStyle" title="What a stream guest's “Send a heart” floats up from over their dancer (and the ♥ by a dancer below): three small gems, ruby hearts (a VIP's diamond hearts) that turn and sparkle, beat on the beat and fade out; or three soap-bubble hearts that pop; or Random: each send one or the other. Saved to settings.json (reforce.Guests.HeartStyle; beatset heartstyle)">
        <span>Guests' hearts</span>
        <div class="dn-grid">
          <button class="toggle" data-style="gem" aria-pressed="false" title="Ruby hearts; a VIP's are diamond hearts">Gems</button>
          <button class="toggle" data-style="soap" aria-pressed="false" title="Soap-bubble hearts that pop">Soap bubbles</button>
          <button class="toggle" data-style="random" aria-pressed="false" title="Each heart sent is either three gems or three soap bubbles, at random">Random</button>
        </div>
      </div>
      <div class="dn-sec" id="dnHeartMeter" title="The heart meter: a glowing ruby heart in the lower right corner (above the drone's picture while that shows) that fills with every heart the guests send while someone is dancing and drains a heart's worth every 20 s. One guest's hearts count at most 2 in 30 s (with 6 to fill), so it takes a few guests together; with only 1 or 2 dancers on stage, 1 or 2 guests can fill it. Full, it brings what is lit under Brings: the mirror ball or the drone for a minute, the lighting rig for its 16 bars (they take turns, skipping any already out; all out: confetti and sparks), then cools down for 5 s. Saved to settings.json (reforce.Guests.HeartMeter, HeartMeterShow, HeartMeterNeed, HeartMeterReward; beatset heartmeter, heartmetershow, heartmeterneed, heartmeterreward)">
        <span>Heart meter <b id="dnHeartMeterNow"></b></span>
        <div class="dn-grid">
          <button class="toggle" data-meter="off" aria-pressed="false" title="No heart meter: hearts only float up">Off</button>
          <button class="toggle" data-meter="fade" aria-pressed="false" title="The meter shows from the first heart that starts it and fades out once it has drained empty">On a heart</button>
          <button class="toggle" data-meter="always" aria-pressed="false" title="The meter shows all the time while someone is dancing (empty until hearts come in)">Always</button>
        </div>
        <div class="rh-grid">
          <label class="field" title="How many hearts fill the meter (3-30). It takes 3 guests sharing them (6: 2 each in 30 s), or as many as are dancing when fewer (2 dancers: 3 each; 1: all of them). Saved (reforce.Guests.HeartMeterNeed; beatset heartmeterneed)">
            <span>Hearts to fill <b id="dnHeartNeedVal">6</b></span><input type="range" id="dnHeartNeed" min="3" max="30" step="1"></label>
        </div>
        <div class="field compact" title="What a full meter brings, any of them (at least one): the lit ones take turns (mirror ball, drone, lighting rig, round), skipping any already out; when every lit one is out, a confetti drop and cold sparks instead. The mirror ball and the drone stay a minute. The lighting rig comes down at once, its hit on the next drop (or the next bar line once it hangs), and goes up after 16 bars whatever Rig show says; the rig's turn while the hearts' rig is still out gives it 8 bars more and a new hit; press Lighting rig to make it yours. Saved (reforce.Guests.HeartMeterReward; beatset heartmeterreward ball,drone,rig)">
          <span>Brings</span><div class="dn-grid" id="dnHeartBrings">
            <button class="toggle" data-bring="ball" aria-pressed="false" title="The mirror ball comes down for a minute">Mirror ball</button>
            <button class="toggle" data-bring="drone" aria-pressed="false" title="The camera drone flies in for a minute">Drone</button>
            <button class="toggle" data-bring="rig" aria-pressed="false" title="The lighting rig comes down: the crowd starts it, the next drop lands its hit; 16 bars, then up">Lighting rig</button></div></div>
      </div>
      </details>
      <details class="dn-more" id="dnNewFold">
        <summary title="Bring on a new dancer of that style: someone new each time, dancing the style's moves and dressed to match (with Max dancers on stage, the oldest leaves). Start next picks the style itself.">New dancer</summary>
        <div class="dn-grid" id="dnNew"></div>
      </details>
      <details class="dn-more" id="dnMore">
        <summary title="Lighting, reflections, the disco floor, size, outline, how human the dancing looks and how the hair moves">Look: light, reflections, floor, size, outline, human, hair</summary>
        <div class="rh-grid">
        <label class="field" title="How much the visuals light the dancers: 0 = a plain studio light, 1 = lit only by the colors on screen (they still never go darker than half the studio light). Saved to settings.json (reforce.Dancer.Lighting).">
          <span>Lit by visuals <b id="dnLightVal">0.75</b></span><input type="range" id="dnLight" min="0" max="1" step="0.05"></label>
        <label class="field" title="The dancers mirrored in the disco floor: 0 = none, 1 = strong; they fade with depth below the floor. Saved to settings.json (reforce.Dancer.Reflection).">
          <span>Reflections <b id="dnReflectVal">0.35</b></span><input type="range" id="dnReflect" min="0" max="1" step="0.05"></label>
        <label class="field" title="How bright the disco floor's lit tiles are: 1 = full (the floor as it was before 2026-11-27), lower = subtler (more of the glossy reflection shows), 0 = no tile lights. Saved to settings.json (reforce.Dancer.FloorLights).">
          <span>Floor lights <b id="dnFloorLightsVal">0.9</b></span><input type="range" id="dnFloorLights" min="0" max="1" step="0.05"></label>
        <label class="field" title="The disco floor's vibe. Auto: a vibe holds 8 bars (reforce.Dancer.FloorHold) and changes on the 8-bar line, never the same twice in a row (Chill only when picked here). Picking one holds it until Auto (not saved).">
          <span>Floor vibe <b id="dnVibeNow"></b></span><select id="dnVibe"><option value="auto">Auto</option></select></label>
        <label class="field" title="Dancer height as a share of the frame height. Saved to settings.json (reforce.Dancer.Height).">
          <span>Size <b id="dnHeightVal">24 %</b></span><input type="range" id="dnHeight" min="0.15" max="0.7" step="0.01"></label>
        <label class="field" title="Cartoon outline width in pixels (at 1080p; 0 = none). Saved to settings.json (reforce.Dancer.Outline).">
          <span>Outline <b id="dnOutlineVal">2 px</b></span><input type="range" id="dnOutline" min="0" max="5" step="0.25"></label>
        <label class="field" title="How long a stream guest dances after tapping “I'm here” (tapping again later brings them back). Saved to settings.json (reforce.Guests.Minutes).">
          <span>Guests stay <b id="dnGuestMinVal">30 min</b></span><input type="range" id="dnGuestMin" min="1" max="60" step="1"></label>
        <label class="field" title="How human the dancing looks: 0 = every dancer exactly on the grid, 1 = each dancer has their own timing, size of moves and posture, with slow drifts and follow-through, 2 = sloppy. Saved to settings.json (reforce.Dancer.Human).">
          <span>Human <b id="dnHumanVal">1.00</b></span><input type="range" id="dnHuman" min="0" max="2" step="0.05"></label>
        <label class="field" title="How hair moves: 0 = the classic swing (each hanging piece swings whole on two springs; short hair still), 1 = hair physics (ponytails, braids and long hair bend, whip and trail, rest on the shoulders and back and are pushed aside by the arms; curls, buns, spikes and short hair bounce and lag a little), 2 = looser. Saved to settings.json (reforce.Dancer.Hair).">
          <span>Hair motion <b id="dnHairVal">1.00</b></span><input type="range" id="dnHair" min="0" max="2" step="0.05"></label>
        </div>
      </details>
      <details class="dn-more" id="dnMocap">
        <summary title="Dance moves recorded from real dancers (AIST++): try them one by one">Mocap moves</summary>
        <div class="row buttons dancerow" title="Every dancer on stage (and each new one) loops the chosen move from its start, beginning on the next bar line, until Stop. Basic: one step, 4 bars, repeated. Routine: a 16-bar choreography (or 8 bars where only half was usable). BPM: the tempo it was recorded at. Not saved.">
          <label class="field compact"><span>Style</span><select id="dnTryGenre"></select></label>
          <label class="field compact dn-try-move"><span>Move</span><select id="dnTryMove"></select></label>
        </div>
        <div class="row buttons dancerow">
          <button id="dnTryPrev" title="The previous move in this style">◀ Prev</button>
          <button id="dnTryPlay" class="toggle" aria-pressed="false" title="Everyone dances the chosen move (on: Stop goes back to their own moves)">Try</button>
          <button id="dnTryNext" title="The next move in this style">Next ▶</button>
          <span class="dn-guest-status" id="dnTryNow"></span>
        </div>
      </details>
      <details class="dn-more" id="dnCircusFold">
        <summary title="Circus tricks by the dancers on the floor, or aerialists coming down from above (a prototype; beatset circus TRICK | off; not saved)">Circus tricks</summary>
        <label class="field compact dn-pick" title="A prototype (Peter 2026-12-18): a circus trick, by dancers on the floor (the number in brackets: how many it takes) or by aerialists of its own coming down from above. Never on drops, never from the guest page (beatset circus TRICK; not saved)">
          <span>Trick</span><select id="dnCircusTrick">
            <option value="tumble">Tumbling (1)</option><option value="poi">Poi (1)</option>
            <option value="fire">Fire poi (1)</option><option value="unicycle">Unicycle (1)</option>
            <option value="wheel">German wheel (1)</option>
            <option value="teeter">Teeterboard (2)</option>
            <option value="hoop">Aerial hoop</option>
            <option value="silks">Aerial silks</option></select></label>
        <div class="dn-grid two">
          <button id="dnCircusGo" title="Start the trick picked above (beatset circus TRICK); another can start while one runs, if there are dancers free">Start</button>
          <button id="dnCircusOff" title="Everyone winds down: each act finishes its move and ends; the aerialists go back up (beatset circus off)">Off</button>
        </div>
        <p class="dn-note" id="dnCircusNow" aria-live="polite"></p>
      </details>
      <details class="dn-more" id="dnPast" hidden>
        <summary title="Stream guests who have checked in before: bring one back on stage by hand, to dance until you send them off or Clear. Each guest's latest look is kept in Guests/ next to settings.json. Blocked guests are listed at the end (✕ unblocks).">Past guests <span id="dnPastCount"></span></summary>
        <ul class="dancing" id="dnPastList"></ul>
        <div class="dn-blocked" id="dnBlocked" hidden></div>
      </details>
      <ul class="dancing" id="dnList" title="Who is on stage, their dance style and the routine they are doing now"></ul>
`;
    // Start next and Clear right under the New dancer fold (Peter 2026-12-01), not at the card's foot: the card's
    // own row (the one with Start next; found before the box's rows join the card).
    const card = after.closest('article');
    const startRow = card && $('.next', card) && $('.next', card).closest('.row');
    after.after(box);
    if (startRow) $('#dnNewFold', box).after(startRow);
    // The guests' hearts fold under Start next / Clear (Peter 2026-12-10), above Look.
    if (startRow) startRow.after($('#dnHeartsFold', box));
    // Who is dancing what goes in the card's collapsed "On stage" section (below the buttons, see buildExtra), so
    // a new dancer never pushes "Start next" down.
    const alive = after.closest('article') && $('.alive', after.closest('article'));
    if (alive) {
      $('.alive-list', alive).hidden = true;
      alive.append($('#dnList', box));
    }
    // The stage's effects (Peter 2026-12-01: "the various ways to trigger things can be in appropriate sections
    // above the particles/sprites/movie/objects row"): their own row of cards above the extra layers, one per effect
    // with its on-drops switch and color; the Dancers card keeps what is about the dancers themselves.
    const stage = document.createElement('section');
    stage.className = 'extras stagefx';
    stage.id = 'stage';
    stage.setAttribute('aria-label', 'Stage effects');
    stage.innerHTML = `
    <div class="extra-grid">
      <article class="card extra stagecard">
        <header class="card-head"><h3 class="lname">Party</h3></header>
        <div class="dn-grid two">
          <button id="dnConfetti" title="Drop confetti on the dancers: it falls over the floor, lands and stays; their feet kick it up (beatset confetti)">Confetti</button>
          <button id="dnBalloons" title="Drop balloons on the dancers: they float down, bounce, and the dancers knock them around (beatset balloons)">Balloons</button>
          <button class="toggle" id="dnBubbles" aria-pressed="false" title="Bubble machines just off both sides blow soap bubbles across the floor; they drift and sink, and pop when a dancer's hand, head or foot touches them or they reach the floor (beatset bubbles; not saved)">Bubbles</button>
          <button id="dnParty" title="Sweep the confetti away, pop the balloons and the bubbles (beatset partyclear)">Sweep up</button>
        </div>
        <div class="dn-grid two">
          <button class="toggle" id="dnSnow" aria-pressed="false" title="Snow (a prototype): flakes fall over the stage and settle on the dance floor; the dancers leave footprints, clear paths with ridges along them and kick it up, the floor showing through where they walked. Heavier when the music is quiet; a gust on every drop. Off: it stops and what lies melts away. On with nobody dancing: it starts with the next dancer (beatset snow; saved, off to start)">Snow</button>
          <button id="dnSnowClear" title="Sweep the snow off the floor now (it keeps snowing while Snow is on, and settles again) (beatset snow clear)">Clear snow</button>
        </div>
        <label class="field compact dn-pick" title="How hard it snows: light, normal or heavy (the flakes and how fast the floor fills). Saved to settings.json (reforce.Dancer.SnowRate; beatset snow light|normal|heavy).">
          <span>Snowfall</span><select id="dnSnowRate"><option value="light">Light</option><option value="normal">Normal</option><option value="heavy">Heavy</option></select></label>
        <label class="field compact dn-pick" title="How deep the snow lies: Dusting (a few centimeters, the first look) or Deep (piled up to the dancers' shins: drifts against the wall and in the corners that the gusts shift, trenches with tall ridges where the dancers walk, their feet sunk in it). Saved to settings.json (reforce.Dancer.SnowDepth; beatset snowdepth dusting|deep).">
          <span>Snow depth</span><select id="dnSnowDepth"><option value="dusting">Dusting</option><option value="deep">Deep</option></select></label>
      </article>
      <article class="card extra stagecard">
        <header class="card-head"><h3 class="lname">Winter</h3></header>
        <div class="dn-grid two">
          <button class="toggle" id="dnChristmas" aria-pressed="false" title="Everything Christmas at once (Peter 2026-12-19): the tree, string lights, presents, the snowman, Santa hats and snow; lit while they all are on. Off: all of them off. Each keeps its own button below (beatset christmas; not saved)">Christmas</button>
          <button class="toggle" id="dnTree" aria-pressed="false" title="A prototype (Peter 2026-12-18): a Christmas tree grows in the back right corner, a garland of bulbs chasing the beat (a new pattern every 4 bars), filling up the tree through a breakdown and blazing on the drop, the star throwing sparks (beatset xmastree; not saved)">Tree</button>
          <button class="toggle" id="dnStringLights" aria-pressed="false" title="A prototype: swags of big old-fashioned bulbs across the top of the frame, chasing and pulsing with the music, swinging on drops (beatset stringlights; not saved)">String lights</button>
          <button class="toggle" id="dnGifts" aria-pressed="false" title="A prototype: wrapped presents under the tree and by the snowman; a drop pops their lids off, out comes confetti and sparkles; 16 bars later new ones (beatset gifts; not saved)">Presents</button>
          <button id="dnGiftsOpen" title="Open the presents on the next beat (beatset gifts open)">Open them</button>
          <button class="toggle" id="dnSnowman" aria-pressed="false" title="A prototype: a snowman in the back left corner bopping along, waving his stick arms; on a drop he jumps and his hat flies off (beatset snowman; not saved)">Snowman</button>
          <button class="toggle" id="dnWinterHats" aria-pressed="false" title="A prototype: everyone dancing in a Santa hat and a scarf; off: their own hats back (beatset dancewinter; not saved)">Santa hats</button>
        </div>
        <label class="field compact dn-pick" title="The tree's and the string lights' bulbs: classic colors or warm white (beatset xmastree / stringlights multi | warm; turns them on)">
          <span>Bulbs</span><select id="dnBulbs"><option value="multi">Colors</option><option value="warm">Warm white</option></select></label>
      </article>
      <article class="card extra stagecard nodancers">
        <header class="card-head"><h3 class="lname">Toons</h3></header>
        <div class="dn-grid two">
          <button class="toggle" id="dnToonFlats" aria-pressed="false" title="Every toon at once (Peter 2026-12-19): the cartoon's performers cut out of the dance scene, flat cards on the floor always facing the camera, each loop locked to the bar, standing roughly as in the scene; lit while any is out; off: all of them off. Reads the local cutouts folder (reforce.Dancer.ToonFlatsDir, ~/reforce/toon_ref/cutouts; never in the repo): nothing there, nothing happens (beatset toonflats on | off; not saved)">All toons</button>
        </div>
        <details class="dn-more" id="dnToonEachFold">
          <summary title="One toggle per toon in the cutouts folder: bring one on or send it off, the others staying as they are (beatset toonflat NAME | -NAME)">Each toon</summary>
          <div class="dn-grid two" id="dnToonEach"><span class="muted">No cutouts found</span></div>
        </details>
      </article>
      <article class="card extra stagecard">
        <header class="card-head"><h3 class="lname">Lights &amp; fog</h3></header>
        <div class="dn-grid two">
          <button class="toggle" id="dnBall" aria-pressed="false" title="A mirror ball comes down over the floor; on the next bar line two pin spots hit it and its spots sweep the floor, the dancers and the visuals, beams showing in the haze. Off: the spots go out on the next beat and it goes back up (beatset mirrorball; not saved)">Mirror ball</button>
          <button class="toggle" id="dnFog" aria-pressed="false" title="Low fog rolls in from the sides and lies round the dancers' shins; their feet stir it. Off: it thins away. On with nobody dancing: it rolls in with the next dancer (beatset fog; saved, on to start)">Fog</button>
          <button class="toggle" id="dnRig" aria-pressed="false" title="A big moment (a prototype, Peter 2026-12-11): a lighting rig comes down on its chains over the dancers, its LED strips chasing, moving heads searching. The next drop (or the next bar line once it hangs) is the hit: blinders, the beams snap open in a fan, a strobe through its first two beats, then a new move every 2 bars (pillars, crossing, converging on a dancer, swirls, out over the crowd...) until you press it again (or for 16 bars: Rig show), a drop in the show a new hit. Brought by the heart meter (Rig · ... (hearts)): 16 bars, then up; pressing it makes it yours. Then the beams close and it goes back up. Started just after a drop, it comes down fast and that drop is the hit. Off: the beams close on the next bar line and it goes up (beatset rig; not saved)">Lighting rig</button>
        </div>
        <label class="field compact dn-pick" title="The color of the pin spots lighting the mirror ball, so of its spots and beams: white (a touch of the visuals' colors), the visuals' colors, a color, or red + blue (one spot each). Changes at once, also while it's lit. Saved to settings.json (reforce.Dancer.BallColor; beatset ballcolor).">
          <span>Spots</span><select id="dnBallColor">
            <option value="white">White</option><option value="visuals">Visuals' colors</option>
            <option value="red">Red</option><option value="blue">Blue</option><option value="redblue">Red + blue</option>
            <option value="green">Green</option><option value="purple">Purple</option><option value="pink">Pink</option>
            <option value="amber">Amber</option></select></label>
        <label class="field compact dn-pick" title="The lighting rig's truss: a halo (a ring) or a rectangle. Changes at once. Saved to settings.json (reforce.Dancer.RigShape; beatset rigshape).">
          <span>Truss</span><select id="dnRigShape"><option value="halo">Halo</option><option value="rect">Rectangle</option></select></label>
        <label class="field compact dn-pick" title="How long the lighting rig's show lasts: until you turn it off (press Lighting rig again: the beams close on the next bar line and it goes up over 4 bars), or 16 bars from its hit. Either way a drop during the show is a new hit. Saved to settings.json (reforce.Dancer.RigHold; beatset righold on|off).">
          <span>Rig show</span><select id="dnRigHold"><option value="on">Until off</option><option value="off">16 bars</option></select></label>
        <label class="field compact dn-pick" title="The lighting rig's beams: Mixed (white or one of a few colors, a new pick with each move), all white, or the lasers' color. Saved to settings.json (reforce.Dancer.RigColor; beatset rigcolor).">
          <span>Rig beams</span><select id="dnRigColor">
            <option value="mixed">Mixed</option><option value="white">White</option><option value="lasers">Lasers' color</option></select></label>
      </article>
      <article class="card extra stagecard">
        <header class="card-head"><h3 class="lname">Lasers</h3></header>
        <div class="dn-grid two">
          <button class="toggle" id="dnLasers" aria-pressed="false" title="Three laser projectors at the back throw fans of beams out over the dancers, blazing in the fog: sweep, scan, cross, tunnel, fan, chase, wave, burst and spin patterns, 4 bars each, a new one on a drop. On from the next beat (beatset lasers; not saved)">Lasers</button>
          <button class="toggle" id="dnSheets" aria-pressed="false" title="Laser sheets: flat planes of laser light across the room (ceiling, layers, lift, stairs, rock, blades and cross patterns, 4 bars each, a new one on a drop). They glow faintly in the haze, draw a bright line where they cut the dancers and the floor, and light up the CO2 smoke as swirling slices. In the lasers' color. On from the next beat (beatset sheets; not saved)">Sheets</button>
        </div>
        <div class="dn-grid two">
          <button class="toggle" id="dnLaserDrops" aria-pressed="false" title="On every drop the beat tracker hears, the lasers come on for 16 bars in a random color (a different one each drop): the beams, the sheets or both (a different pick each drop); while they run this shows the bars left. Their patterns still change every 4 bars and on the drop. Lasers or sheets you turned on yourself stay as they are, in your color. During a drop run its Lasers / Sheets button is lit with a dashed edge: pressing it turns them off (and pressing again turns them on by hand) (beatset laserdrops; not saved)">On drops</button>
          <button class="toggle" id="dnPrism" aria-pressed="false" title="Lasers through a prism, every drop: a big diamond drops in over the dancers, white laser beams converge on it and it throws out fans of rainbow beams that sweep round as it spins, its facets flashing in colors, for 4 bars, fading out over the next 4, then it goes back up. Goes with any of the drop looks (beatset prism; saved)">Prism on drops</button>
        </div>
        <label class="field compact dn-pick" title="The lasers' color: one color, or RGB (the left projector red, the middle green, the right blue). Saved to settings.json (reforce.Dancer.LaserColor; beatset lasercolor).">
          <span>Color</span><select id="dnLaserColor">
            <option value="green">Green</option><option value="red">Red</option><option value="blue">Blue</option>
            <option value="cyan">Cyan</option><option value="magenta">Magenta</option><option value="rgb">RGB</option></select></label>
      </article>
      <article class="card extra stagecard">
        <header class="card-head"><h3 class="lname">CO₂, sparks &amp; flames</h3></header>
        <div class="dn-grid">
          <button id="dnCo2" title="CO2 jets blast up on the next beat for 1.6 s: four along the back, one at each front corner (beatset co2 fire)">CO₂</button>
          <button id="dnCo2Chase" title="Four sweeps of the CO2 jets, one every two beats from the next (each jet pauses between its blasts): each sweep the jets one after another, left to right, a sixteenth apart (beatset co2 chase)">Chase</button>
          <button id="dnSparks" title="Cold-spark fountains, five along the back and one at each front corner, spray for 2 bars from the next beat, lighting the floor, the dancers and the fog warm (beatset sparks fire)">Sparks</button>
        </div>
        <div class="dn-grid">
          <button id="dnPyro" title="Flame jets, six along the back: a column of fire shoots up about 3 m on the next beat, rolls out at the top and burns out within about two seconds, lighting the floor, the dancers and the smoke (beatset pyro fire)">Flames</button>
          <button id="dnPyroChase" title="Four sweeps of short flame shots, one a beat from the next: left to right a sixteenth apart, then back (beatset pyro chase)">Flame chase</button>
          <button id="dnPyroWave" title="Eight beats of flames, one step a beat: all six, outer, middle, inner, all six, inner, middle, outer (beatset pyro wave)">Flame wave</button>
        </div>
        <div id="dnDropLooks">
          <div class="dn-sec" title="Every drop the beat tracker hears fires one of the lit CO₂ looks, both with cold sparks for 2 bars: picked at random, never the same one twice running while the other is lit. None lit: no CO₂ on drops. The last drop's pick has a dot. Saved to settings.json (reforce.Dancer.DropLooks; beatset droplooks)">
            <span>On drops · CO₂ + sparks</span>
            <div class="dn-grid two">
              <button class="toggle" data-look="co2sparks" aria-pressed="false" title="A CO₂ blast and cold sparks for 2 bars, together">CO₂ blast</button>
              <button class="toggle" data-look="co2chase" aria-pressed="false" title="Four sweeps of the CO₂ jets from the drop, left to right, and cold sparks for 2 bars">CO₂ chase</button>
            </div>
          </div>
          <div class="dn-sec" title="Flames on top of the CO₂ and sparks: never, 1 drop in 3 (never two drops running), or every drop; each time one of the lit flame looks, picked at random, never the same one twice running while another is lit. The last drop's pick has a dot. Saved to settings.json (reforce.Dancer.DropFlames, reforce.Dancer.DropLooks; beatset dropflames, droplooks)">
            <span>On drops · Flames</span>
            <div class="dn-grid" id="dnDropFlames">
              <button class="toggle" data-flames="off" aria-pressed="false" title="No flames on drops">Off</button>
              <button class="toggle" data-flames="sometimes" aria-pressed="false" title="Flames on 1 drop in 3, never two drops running">1 in 3</button>
              <button class="toggle" data-flames="every" aria-pressed="false" title="Flames on every drop">Every drop</button>
            </div>
            <div class="dn-grid">
              <button class="toggle" data-look="flames" aria-pressed="false" title="A flame shot on the drop">Shot</button>
              <button class="toggle" data-look="flamechase" aria-pressed="false" title="Four sweeps of flame shots from the drop">Chase</button>
              <button class="toggle" data-look="flamewave" aria-pressed="false" title="Eight beats of flames from the drop: all six, outer, middle, inner, all six, inner, middle, outer">Wave</button>
            </div>
          </div>
        </div>
      </article>
      <article class="card extra stagecard">
        <header class="card-head"><h3 class="lname">Drone</h3></header>
        <div class="dn-grid one">
          <button class="toggle" id="dnDrone" aria-pressed="false" title="A little camera drone flies in over the dancers; what its camera sees shows as a picture in picture in the bottom right corner. A new shot every 4 bars: overhead, fly-through, orbit, reveal, follow (shown here while it flies). Its downwash pushes the fog away and blows the balloons and confetti about. Off: it flies up and away (beatset drone; not saved)">Drone</button>
          <button class="toggle" id="dnDroneSwap" aria-pressed="false" title="Swap the views: while the drone flies (once its picture is fully in), what its camera sees fills the frame and the usual view of the dance floor goes in the picture in the corner. Back as usual when it leaves or this is off (beatset droneswap; not saved)">Swap view</button>
        </div>
        <div class="dn-grid two">
          <button class="toggle" id="dnDroneBust" aria-pressed="false" title="While the drone flies: when a dancer busts a move, it follows them (the follow shot, a little higher and further back so their floor work stays in the picture) from a bar before the bust until it ends, then goes back to its usual shots (beatset dronebust; not saved)">Follows busts</button>
          <button class="toggle" id="dnDroneHearts" aria-pressed="false" title="While the drone flies: when someone on stage sends a heart, its camera turns to the heart and them for a few seconds (drifting over in front of it), then back to its shot. Hearts from guests not on stage are not looked at (beatset droneheart; not saved)">Looks at hearts</button>
        </div>
      </article>
    </div>
`;
    $('#extras').before(stage);
    beatToggle($('#dnQr', box), 'guestqr');
    rememberOpen($('#dnHeartsFold', box), 'reforce.heartsOpen');  // collapsed unless opened
    for (const b of box.querySelectorAll('#dnHeartStyle [data-style]')) {
      b.addEventListener('click', () => {
        for (const o of box.querySelectorAll('#dnHeartStyle [data-style]')) o.setAttribute('aria-pressed', String(o === b));
        bset('heartstyle', b.dataset.style);
      });
    }
    for (const b of box.querySelectorAll('#dnHeartMeter [data-meter]')) {
      b.addEventListener('click', () => {
        for (const o of box.querySelectorAll('#dnHeartMeter [data-meter]')) o.setAttribute('aria-pressed', String(o === b));
        if (b.dataset.meter === 'off') bset('heartmeter', 'off');
        else {
          bset('heartmetershow', b.dataset.meter);
          bset('heartmeter', 'on');
        }
      });
    }
    for (const b of box.querySelectorAll('#dnHeartBrings [data-bring]')) {
      b.addEventListener('click', () => {
        const lit = [...box.querySelectorAll('#dnHeartBrings [data-bring]')].filter((o) =>
          o === b ? o.getAttribute('aria-pressed') !== 'true' : o.getAttribute('aria-pressed') === 'true');
        if (!lit.length) return;  // (at least one)
        b.setAttribute('aria-pressed', String(b.getAttribute('aria-pressed') !== 'true'));
        bset('heartmeterreward', lit.map((o) => o.dataset.bring).join(','));
      });
    }
    $('#dnConfetti', stage).addEventListener('click', () => bset('confetti', 'drop'));
    $('#dnBalloons', stage).addEventListener('click', () => bset('balloons', 'drop'));
    $('#dnParty', stage).addEventListener('click', () => bset('partyclear', 'on'));
    beatToggle($('#dnBall', stage), 'mirrorball');
    beatToggle($('#dnFog', stage), 'fog');
    beatToggle($('#dnSnow', stage), 'snow');
    $('#dnSnowClear', stage).addEventListener('click', () => bset('snow', 'clear'));
    $('#dnSnowRate', stage).addEventListener('change', (e) => bset('snow', e.target.value));
    $('#dnSnowDepth', stage).addEventListener('change', (e) => bset('snowdepth', e.target.value));
    beatToggle($('#dnDrone', stage), 'drone');
    beatToggle($('#dnDroneBust', stage), 'dronebust');
    beatToggle($('#dnDroneHearts', stage), 'droneheart');
    beatToggle($('#dnDroneSwap', stage), 'droneswap');
    // On drops: each chip ticks or unticks its look; the whole list goes (saved). Flames: how often. Lighting a flame
    // look while the flames are off sets them to 1 in 3; turning the flames on with no flame look lit lights all three.
    const flameLooks = ['flames', 'flamechase', 'flamewave'];
    const sendLooks = () => {
      const on = [...stage.querySelectorAll('#dnDropLooks [data-look][aria-pressed="true"]')].map((x) => x.dataset.look);
      bset('droplooks', on.length ? on.join(',') : 'none');
    };
    const setFlames = (v) => {
      for (const o of stage.querySelectorAll('#dnDropFlames [data-flames]')) o.setAttribute('aria-pressed', String(o.dataset.flames === v));
      bset('dropflames', v);
    };
    for (const b of stage.querySelectorAll('#dnDropLooks [data-look]')) {
      b.addEventListener('click', () => {
        const on = b.getAttribute('aria-pressed') !== 'true';
        b.setAttribute('aria-pressed', String(on));
        sendLooks();
        if (on && flameLooks.includes(b.dataset.look) &&
            stage.querySelector('#dnDropFlames [data-flames="off"]').getAttribute('aria-pressed') === 'true') setFlames('sometimes');
      });
    }
    for (const b of stage.querySelectorAll('#dnDropFlames [data-flames]')) {
      b.addEventListener('click', () => {
        setFlames(b.dataset.flames);
        if (b.dataset.flames === 'off') return;
        const lit = flameLooks.some((l) => stage.querySelector(`#dnDropLooks [data-look="${l}"]`).getAttribute('aria-pressed') === 'true');
        if (!lit) {
          for (const l of flameLooks) stage.querySelector(`#dnDropLooks [data-look="${l}"]`).setAttribute('aria-pressed', 'true');
          sendLooks();
        }
      });
    }
    $('#dnCo2', stage).addEventListener('click', () => bset('co2', 'fire'));
    $('#dnCo2Chase', stage).addEventListener('click', () => bset('co2', 'chase'));
    $('#dnBallColor', stage).addEventListener('change', (e) => bset('ballcolor', e.target.value));
    // (The heart meter's rig out: pressing it makes it yours, as Rig show says; press again to send it up.)
    $('#dnRig', stage).addEventListener('click', (e) => {
      const el = e.currentTarget;
      if (el.dataset.heart === '1') {
        el.dataset.heart = '0';
        bset('rig', 'on');
        return;
      }
      const on = el.getAttribute('aria-pressed') !== 'true';
      el.setAttribute('aria-pressed', String(on));
      bset('rig', on ? 'on' : 'off');
    });
    $('#dnRigShape', stage).addEventListener('change', (e) => bset('rigshape', e.target.value));
    $('#dnRigHold', stage).addEventListener('change', (e) => bset('righold', e.target.value));
    $('#dnRigColor', stage).addEventListener('change', (e) => bset('rigcolor', e.target.value));
    $('#dnLaserColor', stage).addEventListener('change', (e) => bset('lasercolor', e.target.value));
    beatToggle($('#dnLasers', stage), 'lasers');
    beatToggle($('#dnSheets', stage), 'sheets');
    beatToggle($('#dnBubbles', stage), 'bubbles');
    beatToggle($('#dnChristmas', stage), 'christmas');
    beatToggle($('#dnTree', stage), 'xmastree');
    beatToggle($('#dnStringLights', stage), 'stringlights');
    beatToggle($('#dnGifts', stage), 'gifts');
    beatToggle($('#dnSnowman', stage), 'snowman');
    beatToggle($('#dnToonFlats', stage), 'toonflats');
    rememberOpen($('#dnToonEachFold', stage), 'reforce.toonEachOpen');
    beatToggle($('#dnWinterHats', stage), 'dancewinter');
    $('#dnGiftsOpen', stage).addEventListener('click', () => bset('gifts', 'open'));
    $('#dnBulbs', stage).addEventListener('change', (e) => {
      if ($('#dnTree').getAttribute('aria-pressed') === 'true') bset('xmastree', e.target.value);
      if ($('#dnStringLights').getAttribute('aria-pressed') === 'true') bset('stringlights', e.target.value);
    });
    beatToggle($('#dnLaserDrops', stage), 'laserdrops');
    beatToggle($('#dnPrism', stage), 'prism');
    $('#dnSparks', stage).addEventListener('click', () => bset('sparks', 'fire'));
    $('#dnPyro', stage).addEventListener('click', () => bset('pyro', 'fire'));
    $('#dnPyroChase', stage).addEventListener('click', () => bset('pyro', 'chase'));
    $('#dnPyroWave', stage).addEventListener('click', () => bset('pyro', 'wave'));
    // One button per style: a new dancer of that style (its "Random <Style>" file).
    const newRow = $('#dnNew', box);
    for (const [style, label, file] of DANCE_STYLES) {
      const b = Object.assign(document.createElement('button'), { textContent: label, title: `A new ${label} dancer` });
      b.dataset.style = style;
      b.addEventListener('click', () => post({ command: `switch:dancer:${file}` }));
      newRow.append(b);
    }
    // A test family (Peter 2026-12-17): two grown-ups and one or two children, together, as pretend guests.
    newRow.append(Object.assign(document.createElement('button'), { textContent: 'Family 👨‍👩‍👧',
      title: 'A test family: two grown-ups and one or two children (2-8) who dance together, kids in front, as pretend guests (name tags; not counted in Max dancers; Send off or Clear). Press Drop! and a child climbs up on a grown-up (beatset dancefamily)',
      onclick: () => bset('dancefamily', 'on') }));
    // The look sliders stay folded away (Max dancers is the one used live).
    rememberOpen($('#dnNewFold', box), 'reforce.dancerNewOpen');
    rememberOpen($('#dnMore', box), 'reforce.dancerMoreOpen');
    rememberOpen($('#dnMocap', box), 'reforce.dancerMocapOpen');
    rememberOpen($('#dnCircusFold', box), 'reforce.dancerCircusOpen');
    // Circus tricks (Peter 2026-12-19: moved here from the Stage row's own card).
    $('#dnCircusGo', box).addEventListener('click', () => bset('circus', $('#dnCircusTrick', box).value));
    $('#dnCircusOff', box).addEventListener('click', () => bset('circus', 'off'));
    rememberOpen($('#dnPast', box), 'reforce.dancerPastOpen');
    setupMoveBrowser(box);
    const vibeSel = $('#dnVibe', box);
    for (const v of library.floorVibes || []) vibeSel.append(new Option(v.name, v.key));
    vibeSel.addEventListener('change', () => bset('dancevibe', vibeSel.value));
    for (const [id, lbl, key, fmt] of [
      ['dnLight', 'dnLightVal', 'dancelight', (v) => v.toFixed(2)],
      ['dnReflect', 'dnReflectVal', 'dancereflect', (v) => v.toFixed(2)],
      ['dnFloorLights', 'dnFloorLightsVal', 'dancefloorlights', (v) => v.toFixed(2)],
      ['dnHeight', 'dnHeightVal', 'danceheight', (v) => Math.round(v * 100) + ' %'],
      ['dnOutline', 'dnOutlineVal', 'danceoutline', (v) => v.toFixed(2).replace(/\.?0+$/, '') + ' px'],
      ['dnHuman', 'dnHumanVal', 'dancehuman', (v) => v.toFixed(2)],
      ['dnHair', 'dnHairVal', 'dancehair', (v) => v.toFixed(2)],
      ['dnMax', 'dnMaxVal', 'dancemax', (v) => String(Math.round(v))],
      ['dnGuestMin', 'dnGuestMinVal', 'guestminutes', (v) => Math.round(v) + ' min'],
      ['dnHeartNeed', 'dnHeartNeedVal', 'heartmeterneed', (v) => String(Math.round(v))],
    ]) beatSlider($('#' + id, box), lbl, key, fmt);
  }
  // Mocap move browser: pick a style, then step through its moves; Try sends beatset dancetry (everyone loops it).
  // Break's floor moves are their own entry after it: "break floor" (low work on the hands, knees and hips).
  const moveGroup = (m) => (m.tier && m.tier !== 'standing' ? `${m.style}:${m.tier}` : m.style);
  function setupMoveBrowser(box) {
    const genreSel = $('#dnTryGenre', box), moveSel = $('#dnTryMove', box), play = $('#dnTryPlay', box);
    const moves = library.danceMoves || [];
    if (!moves.length) {
      $('#dnMocap', box).hidden = true;
      return;
    }
    for (const st of library.danceStyles || []) {
      for (const tier of ['standing', 'floor']) {
        const key = tier === 'standing' ? st.key : `${st.key}:${tier}`;
        const n = moves.filter((m) => moveGroup(m) === key).length;
        if (n) genreSel.append(new Option(`${st.name}${tier === 'standing' ? '' : ' ' + tier} (${n})`, key));
      }
    }
    // Within a style: basic moves first, then routines; a style made of two genres (hip-hop: party and LA) keeps the
    // genre in the label ("party hip-hop basic 3 · dancer 23").
    const fill = () => {
      const own = moves.filter((m) => moveGroup(m) === genreSel.value);
      const one = new Set(own.map((m) => m.label.split(/ (basic|routine) /)[0])).size === 1;
      own.sort((a, b) => Number(a.routine) - Number(b.routine));
      moveSel.replaceChildren(...own.map((m) => new Option(
        (one ? m.label.replace(/^.*? (basic|routine) /, '$1 ') : m.label) + ` · ${m.bpm} bpm`, m.id)));
    };
    const tryNow = () => {
      play.setAttribute('aria-pressed', 'true');
      bset('dancetry', moveSel.value);
    };
    genreSel.addEventListener('change', () => {
      fill();
      if (play.getAttribute('aria-pressed') === 'true') tryNow();
    });
    moveSel.addEventListener('change', () => {
      if (play.getAttribute('aria-pressed') === 'true') tryNow();
    });
    const step = (d) => {
      const n = moveSel.options.length;
      if (!n) return;
      moveSel.selectedIndex = (moveSel.selectedIndex + d + n) % n;
      tryNow();
    };
    $('#dnTryPrev', box).addEventListener('click', () => step(-1));
    $('#dnTryNext', box).addEventListener('click', () => step(1));
    play.addEventListener('click', () => {
      if (play.getAttribute('aria-pressed') === 'true') {
        play.setAttribute('aria-pressed', 'false');
        bset('dancetry', 'off');
      } else tryNow();
    });
    genreSel.fillMoves = fill;
    fill();
  }
  function updateMoveBrowser(r) {
    const play = $('#dnTryPlay'), now = $('#dnTryNow');
    if (!play || r.danceTry === undefined) return;
    const on = !!r.danceTry;
    play.setAttribute('aria-pressed', String(on));
    play.textContent = on ? 'Stop' : 'Try';
    const m = on && (library.danceMoves || []).find((x) => x.id === r.danceTry);
    now.textContent = m ? 'trying: ' + m.label : '';
    if (m && $('#dnTryMove').value !== m.id) {
      const g = $('#dnTryGenre');
      if (g.value !== moveGroup(m)) {
        g.value = moveGroup(m);
        if (g.fillMoves) g.fillMoves();
      }
      $('#dnTryMove').value = m.id;
    }
  }
  // Past guests: one row each (name, style, when last seen) with Bring on, or "on stage" while they dance.
  const STYLE_LABEL = Object.fromEntries(DANCE_STYLES);
  const OLD_STYLE = { robot: 'pop', rave: 'house', retro: 'lock', chill: 'jazz' };
  function updatePastGuests(r) {
    const box = $('#dnPast'), list = $('#dnPastList');
    if (!box || !r.guestBook) return;
    // Shown when there is anyone to bring back or anyone blocked (blocked guests are listed inside it).
    box.hidden = !r.guestBook.length && !(r.guestsBlocked || []).length;
    const onStage = new Set((r.danceRuns || []).filter((d) => d.guest && !d.leaving).map((d) => d.guest));
    const sig = r.guestBook.map((g) => `${g.id}=${g.label}:${g.style}:${g.seen}:${g.family || ''}:${onStage.has(g.id) ? 1 : 0}`).join('|');
    if (list.dataset.sig === sig) return;
    list.dataset.sig = sig;
    setText($('#dnPastCount'), r.guestBook.length ? `(${r.guestBook.length})` : '');
    const when = (ms) => {
      if (!ms) return '';
      const d = new Date(ms);
      return d.toLocaleDateString(undefined, { month: 'short', day: 'numeric' }) + ' ' +
        d.toLocaleTimeString(undefined, { hour: 'numeric', minute: '2-digit' });
    };
    list.replaceChildren(...r.guestBook.map((g) => {
      const li = document.createElement('li');
      li.className = 'dn-run';
      const style = OLD_STYLE[g.style] || g.style;
      // A family (docs/guests.md "Families"): Bring on brings them all.
      const kin = g.family ? r.guestBook.filter((o) => o.family === g.family && o.id !== g.id).map((o) => o.label) : [];
      li.append(Object.assign(document.createElement('span'), { className: 'dn-what',
        textContent: `${g.label} (${STYLE_LABEL[style] || style || '?'}) · seen ${when(g.seen)}` +
          (kin.length ? ` · with ${kin.join(', ')}` : '') }));
      if (onStage.has(g.id)) {
        li.append(Object.assign(document.createElement('span'), { className: 'muted', textContent: 'on stage' }));
      } else {
        const on = Object.assign(document.createElement('button'), { className: 'mini', textContent: 'Bring on',
          title: `Put ${g.label} on stage${g.family ? ' with their family' : ''}, dancing until you send them off or Clear` });
        on.addEventListener('click', () => bset('guestcall', g.id));
        li.append(on);
      }
      return li;
    }));
  }
  // "just now", "40 s ago", "12 min ago", "1 h 5 min ago".
  function agoText(ms) {
    const sec = Math.max(0, Math.floor(ms / 1000));
    if (sec < 10) return 'just now';
    if (sec < 60) return `${sec} s ago`;
    const min = Math.floor(sec / 60);
    if (min < 60) return `${min} min ago`;
    return `${Math.floor(min / 60)} h${min % 60 ? ` ${min % 60} min` : ''} ago`;
  }
  function updateDancers(r, full) {
    updatePastGuests(r);
    const list = $('#dnList');
    if (!list) return;
    if (r.dancing) {
      // One row per dancer: what they are doing, Send off, and Block for stream guests. Rows are rebuilt only when
      // who is on stage changes (the text updates in place, so a click is never lost to a re-render).
      const runs = r.danceRuns || r.dancing.map((d, i) => ({ id: -1 - i, name: d, guest: '', leaving: false }));
      const sig = runs.map((d) => `${d.id}:${d.leaving ? 1 : 0}`).join('|');
      if (list.dataset.sig !== sig) {
        list.dataset.sig = sig;
        list.replaceChildren(...runs.map((d) => {
          const li = document.createElement('li');
          li.className = 'dn-run';
          // Who (name, style, when they last tagged in) on a line of its own over what they are doing: the buttons
          // can't squeeze the name out (Peter 2026-12-02), they wrap under it instead.
          const text = Object.assign(document.createElement('div'), { className: 'dn-text' });
          const who = Object.assign(document.createElement('div'), { className: 'dn-who' });
          who.append(Object.assign(document.createElement('span'), { className: 'dn-name' }),
            Object.assign(document.createElement('span'), { className: 'dn-tagged',
              title: 'How long ago they last tagged in from the guest page: checked in, changed their dancer, stay, style or Solo / Mingle / Crew, said something, sent a heart, asked to bust a move' }));
          text.append(who, Object.assign(document.createElement('div'), { className: 'dn-what' }));
          li.append(text);
          if (d.id >= 0 && !d.leaving) {
            const off = Object.assign(document.createElement('button'), { className: 'mini', textContent: 'Send off',
              title: 'Wave goodbye and leave the stage now' });
            off.addEventListener('click', () => bset('dancerleave', String(d.id)));
            const brk = Object.assign(document.createElement('button'), { className: 'mini dn-bust', textContent: 'Bust a move',
              title: 'Bust a move: from their next 8-bar point, two whole break routines with floor work in them (32 bars), whatever their style; then their own moves again (beatset dancebust)' });
            brk.addEventListener('click', () => bset('dancebust', String(d.id)));
            const heart = Object.assign(document.createElement('button'), { className: 'mini', textContent: '\u2665',
              title: 'Hearts float up from over them, as when a guest sends a heart from the page: gems or soap bubbles (Guests\' hearts above; a VIP\'s gems are diamonds; beatset danceheart)' });
            heart.addEventListener('click', () => bset('danceheart', String(d.id)));
            const vip = Object.assign(document.createElement('button'), { className: 'mini dn-vip', textContent: 'VIP',
              title: 'Into the VIP section (front left, roped off, with a bouncer at the gate) or out of it again, over what a guest chose on the page; it comes up when someone wants in and goes when the last one leaves; a family goes in and out together (beatset dancevip)' });
            vip.addEventListener('click', () => bset('dancevip', `${d.id}=${vip.getAttribute('aria-pressed') === 'true' ? 'off' : 'on'}`));
            // Bottle service (Peter 2026-12-09): for a dancer in the VIP, as when a guest orders one on the page.
            const bottle = Object.assign(document.createElement('select'), { className: 'mini dn-bottle',
              title: 'Bottle service (in the VIP only): two servers bring a bottle out, one holding it high, one with a sparkler, and set it on a table in the VIP\'s corner, where it stays 5 minutes (beatset dancebottle)' });
            bottle.append(new Option('Bottle\u2026', ''), new Option('Vodka', 'vodka'), new Option('Tequila', 'tequila'),
              new Option('Scotch', 'scotch'));
            bottle.disabled = d.vip !== 'in' || d.child;
            if (d.child) bottle.title = 'No bottle service for children';
            bottle.addEventListener('change', () => {
              if (bottle.value) bset('dancebottle', `${d.id}=${bottle.value}`);
              bottle.value = '';
            });
            li.append(brk, heart, vip, bottle, off);
            if (d.guest) {
              const block = Object.assign(document.createElement('button'), { className: 'mini', textContent: 'Block',
                title: `Send ${d.name} off and never put this guest on stage again (Unblock below). Saved to settings.json (reforce.Guests.Blocked).` });
              block.addEventListener('click', () => {
                const ids = new Set((list.dataset.blocked || '').split(',').filter(Boolean));
                ids.add(d.guest);
                bset('guestsblocked', [...ids].join(',') || 'none');
              });
              li.append(block);
            }
          }
          return li;
        }));
      }
      [...list.children].forEach((li, i) => {
        // r.dancing[i]: "NAME (STYLE): what they are doing".
        const line = r.dancing[i] || '', run = runs[i] || {};
        const cut = line.indexOf('): ', (run.name || '').length);
        setText($('.dn-name', li), cut < 0 ? line : line.slice(0, cut + 1));
        setText($('.dn-what', li), cut < 0 ? '' : line.slice(cut + 3));
        setText($('.dn-tagged', li), run.guest && run.tagged > 0 ? agoText(Date.now() - run.tagged) : '');
        const brk = $('.dn-bust', li);
        if (brk) brk.setAttribute('aria-pressed', String(!!(runs[i] && runs[i].bustMove)));
        const vip = $('.dn-vip', li);
        if (vip) {
          // In or on the way in: lit (dashed while on the way, as the lasers during a drop run).
          const v = run.vip || '';
          vip.setAttribute('aria-pressed', String(v === 'in' || v === 'going in' || v === 'waiting'));
          vip.classList.toggle('dn-way', v === 'going in' || v === 'going out' || v === 'waiting');
        }
        const bottle = $('.dn-bottle', li);
        if (bottle) bottle.disabled = (run.vip || '') !== 'in' || !!run.child;
      });
    }
    if (r.guestsBlocked) {
      const box = $('#dnBlocked');
      const ids = r.guestsBlocked.map((g) => g.id);
      list.dataset.blocked = ids.join(',');
      const sig = r.guestsBlocked.map((g) => g.id + '=' + g.name).join('|');
      if (box && box.dataset.sig !== sig) {
        box.dataset.sig = sig;
        box.hidden = !ids.length;
        box.replaceChildren(Object.assign(document.createElement('span'), { className: 'muted', textContent: 'Blocked guests: ' }),
          ...r.guestsBlocked.map((g) => {
            const b = Object.assign(document.createElement('button'), { className: 'mini',
              textContent: `${g.name || g.id} ✕`, title: 'Unblock: this guest can join the floor again' });
            b.addEventListener('click', () => bset('guestsblocked', ids.filter((x) => x !== g.id).join(',') || 'none'));
            return b;
          }));
      }
    }
    if (!full) return;
    $('#dnQr').setAttribute('aria-pressed', String(!!r.guestQr));
    for (const b of document.querySelectorAll('#dnHeartStyle [data-style]'))
      b.setAttribute('aria-pressed', String(b.dataset.style === (r.guestHeartStyle || 'gem')));
    {
      const mode = r.heartMeter === false ? 'off' : r.heartMeterShow || 'fade';
      for (const b of document.querySelectorAll('#dnHeartMeter [data-meter]'))
        b.setAttribute('aria-pressed', String(b.dataset.meter === mode));
      if (r.heartMeterReward) {
        const lit = (r.heartMeterReward === 'auto' ? 'ball,drone' : r.heartMeterReward).split(',');
        for (const b of document.querySelectorAll('#dnHeartBrings [data-bring]'))
          b.setAttribute('aria-pressed', String(lit.includes(b.dataset.bring)));
      }
      setText($('#dnHeartMeterNow'), r.heartMeter === false ? ''
        : r.heartMeterCooldown > 0 ? `· cooling ${Math.ceil(r.heartMeterCooldown)} s`
        : r.heartMeterHearts > 0.05 ? `· ${r.heartMeterHearts.toFixed(1)} of ${r.heartMeterNeed}` : '');
    }
    $('#dnBall').setAttribute('aria-pressed', String(!!r.danceBall));
    $('#dnFog').setAttribute('aria-pressed', String(!!r.danceFog));
    $('#dnSnow').setAttribute('aria-pressed', String(!!r.danceSnow));
    if (r.danceSnowRate && document.activeElement !== $('#dnSnowRate')) $('#dnSnowRate').value = r.danceSnowRate;
    if (r.danceSnowDepth && document.activeElement !== $('#dnSnowDepth')) $('#dnSnowDepth').value = r.danceSnowDepth;
    $('#dnRig').setAttribute('aria-pressed', String(!!r.danceRig));
    {
      const ph = { lowering: 'coming down', show: 'show', closing: 'closing', raising: 'going up' }[r.danceRigPhase];
      setText($('#dnRig'), ph ? `Rig · ${ph}${r.danceRigHeart ? ' (hearts)' : ''}` : 'Lighting rig');
      $('#dnRig').dataset.heart = r.danceRigHeart ? '1' : '0';
    }
    if (r.danceRigShape && document.activeElement !== $('#dnRigShape')) $('#dnRigShape').value = r.danceRigShape;
    if (typeof r.danceRigHold === 'boolean' && document.activeElement !== $('#dnRigHold')) $('#dnRigHold').value = r.danceRigHold ? 'on' : 'off';
    if (r.danceRigColor && document.activeElement !== $('#dnRigColor')) $('#dnRigColor').value = r.danceRigColor;
    $('#dnDrone').setAttribute('aria-pressed', String(!!r.danceDrone));
    setText($('#dnDrone'), r.danceDrone && r.danceDroneShot ? `Drone · ${r.danceDroneShot}` : 'Drone');
    $('#dnDroneBust').setAttribute('aria-pressed', String(!!r.danceDroneBust));
    $('#dnDroneHearts').setAttribute('aria-pressed', String(!!r.danceDroneHearts));
    $('#dnDroneSwap').setAttribute('aria-pressed', String(!!r.danceDroneSwap));
    {
      const looks = new Set((r.danceDropLooks || 'none').split(','));
      const last = new Set((r.danceDropLook || '').split(','));
      for (const b of document.querySelectorAll('#dnDropLooks [data-look]')) {
        b.setAttribute('aria-pressed', String(looks.has(b.dataset.look)));
        b.classList.toggle('dn-last', last.has(b.dataset.look));
      }
      for (const b of document.querySelectorAll('#dnDropFlames [data-flames]'))
        b.setAttribute('aria-pressed', String(b.dataset.flames === (r.danceDropFlames || 'off')));
    }
    // Max dancers 0: no new characters (stream guests only).
    for (const b of document.querySelectorAll('#dnNew button[data-style]')) {
      b.disabled = r.danceMax === 0;
      b.title = r.danceMax === 0 ? 'Max dancers is 0: stream guests only' : `A new ${b.textContent} dancer`;
    }
    // The floor's things need someone dancing: the Stage row dims (a toggle that is on can still be turned off).
    const stageRow = $('#stage');
    if (stageRow) {
      stageRow.classList.toggle('empty', r.danceStage === false);
      stageRow.title = r.danceStage === false ? 'Nobody on the floor: these need dancers or toons on stage (they leave with the last one)' : '';
    }
    for (const id of ['dnConfetti', 'dnBalloons', 'dnBubbles', 'dnParty', 'dnTree', 'dnStringLights', 'dnGifts', 'dnGiftsOpen', 'dnSnowman', 'dnCircusGo', 'dnBall', 'dnRig', 'dnLasers', 'dnSheets', 'dnDrone', 'dnCo2', 'dnCo2Chase', 'dnSparks', 'dnPyro', 'dnPyroChase', 'dnPyroWave']) {
      const b = $('#' + id);
      b.disabled = r.danceStage === false && b.getAttribute('aria-pressed') !== 'true';
    }
    if (r.danceBallColor && document.activeElement !== $('#dnBallColor')) $('#dnBallColor').value = r.danceBallColor;
    if (r.danceLaserColor && document.activeElement !== $('#dnLaserColor')) $('#dnLaserColor').value = r.danceLaserColor;
    $('#dnLasers').setAttribute('aria-pressed', String(!!r.danceLasers));
    $('#dnSheets').setAttribute('aria-pressed', String(!!r.danceSheets));
    // A drop's run: lit, marked (dashed), so pressing turns it off (Peter 2026-12-02).
    $('#dnLasers').classList.toggle('by-drop', !!r.danceLasersByDrop);
    $('#dnSheets').classList.toggle('by-drop', !!r.danceSheetsByDrop);
    $('#dnBubbles').setAttribute('aria-pressed', String(!!r.danceBubbles));
    $('#dnTree').setAttribute('aria-pressed', String(!!r.danceTree));
    $('#dnChristmas').setAttribute('aria-pressed', String(!!(r.danceTree && r.danceStringLights && r.danceGifts &&
                                                             r.danceSnowman && r.danceWinterHats && r.danceSnow)));
    $('#dnStringLights').setAttribute('aria-pressed', String(!!r.danceStringLights));
    $('#dnGifts').setAttribute('aria-pressed', String(!!r.danceGifts));
    $('#dnSnowman').setAttribute('aria-pressed', String(!!r.danceSnowman));
    $('#dnToonFlats').setAttribute('aria-pressed', String(!!r.danceToonFlats));
    showToonEach(r.danceToonFlatNames || [], r.danceToonFlatPerformers || [], r.danceToonFlatOn || []);
    $('#dnWinterHats').setAttribute('aria-pressed', String(!!r.danceWinterHats));
    setText($('#dnCircusNow'), r.danceCircusError ? r.danceCircusError : r.danceCircus ? `Now: ${r.danceCircus}` : 'No tricks running');
    $('#dnCircusNow').classList.toggle('error', !!r.danceCircusError && !r.danceCircus);
    $('#dnCircusOff').disabled = !r.danceCircus;
    if (r.danceTreeBulbs && document.activeElement !== $('#dnBulbs')) $('#dnBulbs').value = r.danceTreeBulbs;
    $('#dnLaserDrops').setAttribute('aria-pressed', String(!!r.danceLaserDrops));
    setText($('#dnLaserDrops'), r.danceLaserDropBars > 0 ? `On drops · ${r.danceLaserDropBars} bars` : 'On drops');
    $('#dnPrism').setAttribute('aria-pressed', String(!!r.dancePrism));
    setText($('#dnPrism'), r.dancePrismFiring ? 'Prism · firing' : 'Prism on drops');
    // The settings (drops, the drone's) stay pressable with nobody dancing, dimmed like the rest (Peter 2026-12-06).
    for (const b of [$('#dnFog'), $('#dnSnow'), $('#dnSnowClear'), $('#dnLaserDrops'), $('#dnPrism'), $('#dnDroneSwap'), $('#dnDroneBust'), $('#dnDroneHearts'),
                     ...document.querySelectorAll('#dnDropLooks button')])
      b.classList.toggle('dim', r.danceStage === false && b.getAttribute('aria-pressed') !== 'true');
    // The flame looks dim while the flames are off on drops (still pressable).
    if ((r.danceDropFlames || 'off') === 'off')
      for (const b of document.querySelectorAll('#dnDropLooks [data-look^="flame"]')) b.classList.add('dim');
    setText($('#dnGuestStatus'), !r.guests ? 'Stream guests off' : !r.guestStatus ? 'Stream guests: connecting…'
      : r.guestStatus === 'ok' ? `Stream guests: ${r.guestArrivals || 0} check-in${r.guestArrivals === 1 ? '' : 's'} this session`
      : `Stream guests: ⚠ ${r.guestStatus}`);
    {
      const vibeSel = $('#dnVibe');
      if (vibeSel && document.activeElement !== vibeSel) vibeSel.value = r.danceVibeForced ? r.danceVibe : 'auto';
      const now = (library.floorVibes || []).find((v) => v.key === r.danceVibe);
      setText($('#dnVibeNow'), r.danceVibeForced || !now ? '' : `(now ${now.name})`);
    }
    for (const [id, v] of [['dnLight', r.danceLighting], ['dnReflect', r.danceReflection], ['dnFloorLights', r.danceFloorLights], ['dnHeight', r.danceHeight],
                           ['dnOutline', r.danceOutline], ['dnHuman', r.danceHuman], ['dnHair', r.danceHair], ['dnMax', r.danceMax], ['dnGuestMin', r.guestMinutes],
                           ['dnHeartNeed', r.heartMeterNeed]])
      beatSliderShow(id, v);
  }
  function updateRhythm(r, full) {
    if (!r) return;
    updateDancers(r, full);
    updateMoveBrowser(r);
    const strip = $('#rhPhrase');
    const bars = Math.max(1, Math.round(r.bars || 16));
    if (strip.children.length !== bars) {
      strip.textContent = '';
      for (let k = 0; k < bars; ++k) strip.append(document.createElement('i'));
      strip.style.setProperty('--bars', bars);
    }
    const on = !!r.on;
    strip.classList.toggle('off', !on);
    const now = on ? Math.max(0, Math.min(bars - 1, r.barInPhrase | 0)) : -1;
    const cells = strip.children;
    for (let k = 0; k < cells.length; ++k) {
      cells[k].classList.toggle('now', k === now);
      cells[k].classList.toggle('done', on && k < now);
    }
    setScale($('#rhKick'), 'X', r.kick || 0);
    setScale($('#rhBuild'), 'X', r.breakdown ? r.build || 0 : r.drop || 0);
    const dt = $('#rhDropText');
    const hit = (r.drop || 0) > 0.3;
    dt.classList.toggle('hit', hit);
    setText(dt, hit ? `drop! (${r.drops || 0} so far)` : r.breakdown ? `breakdown · build ${Math.round((r.build || 0) * 100)} %`
      : (r.drops ? `${r.drops} drop${r.drops === 1 ? '' : 's'} so far` : 'waiting for a breakdown'));
    if (r.recentDrops !== undefined) renderRecentDrops(r.recentDrops);
    if (r.goodMixNote !== undefined) gmNote = { text: r.goodMixNote, epoch: r.goodMixNoteEpoch || 0 };
    if (r.goodMixes !== undefined) { goodMixes = r.goodMixes; renderGoodMixStatus(); }
    if (r.hearts !== undefined) {
      hearts = r.hearts;
      // New hearts while the list is open are seen as they come.
      if (!$('#heartsList').hidden && hearts.length) localStorage.setItem(HEARTS_SEEN, String(Math.max(...hearts.map((h) => h.last))));
      renderHearts();
    }
    if (r.nowPlayingLine !== undefined) setText($('#rhNpLine'), r.nowPlayingLine || 'nothing yet (needs rkbx_link)');
    if (r.sayLine !== undefined) {
      setText($('#sayLine'), r.say ? `“${r.say}” · ${r.sayLine}` : '');
      setText($('#saySummary'), r.say ? 'showing' : 'none');
      setText($('#sayStatus'), r.say ? r.sayLine : '');
      $('#sayStatus').title = r.say ? `“${r.say}” · ${r.sayLine}` : 'What shows now';
      $('#sayStatus').classList.toggle('on', !!r.say);
      $('#saySummary').classList.toggle('on', !!r.say);
    }
    if (r.lyricsLine !== undefined)
      setText($('#rhLyLine'), (r.lyricsLine || 'no lyrics for what is loaded') + (r.lyricsLibrary ? ' · ' + r.lyricsLibrary : ''));
    if (r.deckInputs !== undefined) {
      // Decks, then each input colored by whether it is there (missing ones start with "no ").
      const el = $('#rhDeckLine');
      const key = (r.decks || '') + '|' + (r.deckInputs || '');
      if (el.dataset.key !== key) {
        el.dataset.key = key;
        el.textContent = '';
        if (r.deckInputs) {
          if (r.decks) el.append(Object.assign(document.createElement('span'), { className: 'decks', textContent: r.decks }));
          for (const part of r.deckInputs.split(' · ')) {
            const s = document.createElement('span');
            s.className = part.startsWith('no ') ? 'in bad' : 'in ok';
            s.textContent = part;
            el.append(s);
          }
        }
      }
    }
    if (r.how !== undefined || full) {
      const how = r.how || 'none';
      const conf = Number(r.confidence || 0);
      const phraseNo = on ? Math.floor(Number(r.phrase || 0)) : 0;
      const status = !on ? 'no beat clock'
        : how === 'auto' ? `auto · ${(conf * 100).toFixed(0)} % sure · phrase ${phraseNo}`
        : how === 'manual' ? `set by hand · phrase ${phraseNo}`
        : how === 'deck' ? `deck ${(r.deck ?? -1) + 1} start · phrase ${phraseNo}`
        : `guessing (Link bar 1) · phrase ${phraseNo}`;
      setText($('#rhStatus'), status);
      setText($('#rhSummary'), status);  // the fold's line, seen while closed
      $('#rhSummary').classList.toggle('on', on);
    }
    if (!full) return;
    $('#rhAuto').setAttribute('aria-pressed', String(!!r.autoAlign));
    $('#rhDecks').setAttribute('aria-pressed', String(r.deckStarts !== false));
    $('#rhDropSwitch').setAttribute('aria-pressed', String(!!r.dropSwitch));
    $('#rhNp').setAttribute('aria-pressed', String(!!r.nowPlaying));
    $('#rhLy').setAttribute('aria-pressed', String(!!r.lyrics));
    // The closed folds' lines: shown or not.
    setText($('#npSummary'), r.nowPlaying ? 'shown' : 'off');
    $('#npSummary').classList.toggle('on', !!r.nowPlaying);
    setText($('#lySummary'), r.lyrics ? (r.lyricsReviewedOnly ? 'shown (reviewed only)' : 'shown') : 'off');
    $('#lySummary').classList.toggle('on', !!r.lyrics);
    $('#rhLyReviewed').setAttribute('aria-pressed', String(!!r.lyricsReviewedOnly));
    const sel = (id, v) => { const el = $('#' + id); if (document.activeElement !== el && v !== undefined) el.value = String(v); };
    sel('rhBars', bars);
    sel('rhQuantize', r.quantize);
    sel('rhQuantizeManual', r.quantizeManual);
    sel('rhQuantizeSpawn', r.quantizeSpawn);
    sel('rhNpCorner', r.nowPlayingCorner);
    sel('rhLyPosition', r.lyricsPosition);
    sel('sayStyle', r.sayStyle);
    sel('sayTime', r.sayTime);
    for (const [id, v] of [['rhZoom', r.kickZoom], ['rhRot', r.kickRotate], ['rhDecay', r.kickDecayMs],
                           ['rhNpSize', r.nowPlayingSize], ['rhNpSwitch', r.nowPlayingSwitch],
                           ['rhNpShadow', r.nowPlayingShadow], ['rhNpShadowFrom', r.nowPlayingShadowFrom],
                           ['rhLySize', r.lyricsSize], ['rhLyOffset', r.lyricsOffsetMs], ['saySize', r.saySize]])
      beatSliderShow(id, v);
  }

  // ------------------------------------------------------------ state
  function apply(s) {
    state = s;
    stateAt = performance.now();
    updateGlobal(s);
    updateVideo(s.video);
    updateMilk(s.milk);
    updateLook(s.look);
    updateRhythm(s.rhythm, true);
    for (const key of MAIN) updateLayer(views.get(key), stateLayer(key));
    for (const key of EXTRA) {
      const v = views.get(key);
      if (v) updateExtra(v, stateLayer(layerOf(key)));
    }
    tickCountdowns();
  }

  // SSE `live` event (20 Hz between full states): meters, Link, progress, countdowns.
  function applyLive(lv) {
    if (!state) return;
    stateAt = performance.now();
    state.simTime = lv.simTime;
    state.fps = lv.fps;
    if (lv.audio) state.audio = lv.audio;
    for (const l of lv.layers || []) {
      const ls = stateLayer(l.key);
      if (ls) Object.assign(ls, l);
    }
    if (lv.video && state.video) state.video.crossfade = lv.video.crossfade;
    if (lv.video && lv.video.lights && state.video && state.video.lights) {
      Object.assign(state.video.lights, lv.video.lights);
      drawLightsPreview(state.video.lights);
    }
    if (lv.rhythm && state.rhythm) {
      Object.assign(state.rhythm, lv.rhythm);
      updateRhythm(state.rhythm, false);
    }
    updateMeters(state.audio, false);
    updateStats(state);
    for (const key of MAIN) updateProgress(views.get(key), stateLayer(key));
    for (const key of EXTRA) {
      const v = views.get(key);
      if (v) extraCountdown(v, stateLayer(layerOf(key)));
    }
    if (lv.milk && state.milk) {
      Object.assign(state.milk, lv.milk);
      setScale($('#mdFade'), 'X', lv.milk.crossfade >= 0 ? lv.milk.crossfade : 0);
    }
    const vf = state.video ? state.video.crossfade : -1;
    setScale($('#vFade'), 'X', vf >= 0 ? vf : 0);
    tickCountdowns();
  }

  let es = null;
  // Live updates (meters, Link, progress bars, countdowns) at 10 Hz (Peter 2026-11-22: no rate menu).
  const kLiveRate = 10;

  function connect() {
    const dot = $('#conn');
    if (!window.EventSource) {
      // Fallback: poll.
      setInterval(async () => {
        try {
          const r = await fetch(api('/api/state'));
          if (r.ok) { apply(await r.json()); dot.className = 'dot ok'; } else dot.className = 'dot bad';
        } catch { dot.className = 'dot bad'; }
      }, 500);
      return;
    }
    if (es) return;
    es = new EventSource(api(`/api/events?live=${kLiveRate}`));
    es.onopen = () => { dot.className = 'dot ok'; dot.title = 'connected'; };
    es.onerror = () => { dot.className = 'dot bad'; dot.title = 'reconnecting…'; };
    es.onmessage = (e) => {
      try { apply(JSON.parse(e.data)); } catch { /* ignore a bad frame */ }
    };
    es.addEventListener('live', (e) => {
      try { applyLive(JSON.parse(e.data)); } catch { /* ignore a bad frame */ }
    });
  }

  // A hidden tab (another tab in front, window minimized) stops the stream: no CPU
  // here or in reforce. Showing it again reconnects; the first event is a full state.
  document.addEventListener('visibilitychange', () => {
    if (!window.EventSource) return;
    if (document.hidden) {
      if (es) { es.close(); es = null; }
      clearTimeout(linkTimer);
      const dot = $('#conn');
      dot.className = 'dot';
      dot.title = 'paused (tab hidden)';
    } else {
      connect();
    }
  });

  // The library and a first state. Until reforce answers (the page opened before it started, or it is restarting),
  // try again every 2 s: the cards are built from the library, so building them without it would leave them empty.
  async function loadFirst() {
    for (let tries = 0; ; ++tries) {
      try {
        const [lr, sr] = await Promise.all([fetch(api('/api/library')), fetch(api('/api/state'))]);
        if (lr.status === 401 || sr.status === 401) {
          toast('Access denied: open the URL with ?token=… from the reforce log or window title.');
          $('#conn').className = 'dot bad';
          return null;
        }
        if (lr.ok && sr.ok) return { library: await lr.json(), first: await sr.json() };
      } catch { /* not running yet */ }
      if (tries === 0) toast('Cannot reach reforce: trying again…');
      $('#conn').className = 'dot bad';
      $('#conn').title = 'waiting for reforce…';
      await new Promise((r) => setTimeout(r, 2000));
    }
  }

  async function init() {
    setupGlobal();
    const got = await loadFirst();
    if (!got) return;
    library = got.library;
    const first = got.first;
    $('#toast').hidden = true;
    library.layers = library.layers || [];
    library.themes = library.themes || [];

    const layers = $('#layers');
    for (const key of MAIN) layers.append(buildLayer(key));
    layers.append($('#milkCard'));  // MilkDrop: the fourth card of the row (a tab on phones)
    const extraGrid = $('#extraGrid');
    for (const key of EXTRA) {
      const cfgs = libLayer(layerOf(key)).configs;
      const hasLib = key === 'movie' ? cfgs.some((c) => c.movie) : cfgs.length > 0;
      const hasState = first && first.layers && first.layers.some((l) => l.key === layerOf(key));
      if (!hasLib && !hasState) continue;
      const card = buildExtra(key);
      if (key === 'union') {
        // A Union shapes FlowField transitions: it lives at the foot of the FlowField card.
        card.classList.add('union-sub');
        views.get('flowfield').root.append(card);
      } else extraGrid.append(card);
    }
    $('#extras').hidden = !extraGrid.children.length;
    setupTabs();
    setupScrollIntent();
    setupFavSearch();
    $('#favEdit').addEventListener('click', () => {
      favEditing = !favEditing && favorites.length > 0;
      renderFavorites();
    });
    $('#favDrop').addEventListener('click', () => post({ action: 'beatset', key: 'drop', value: '' }));
    $('#favClear').addEventListener('click', () => {
      post({ command: 'kill:sprite' });
      post({ command: 'kill:object' });
    });
    setupReview();
    Promise.all([loadFavorites(), loadHidden()]).then(() => {
      renderFavorites();
      for (const v of views.values()) if (v.list) renderList(v);
      updateReviewButton();
    });
    setupVideo();
    setupLook();
    setupRhythm();
    setupMarks();
    if (first) apply(first);
    connect();
    setInterval(tickCountdowns, 250);
  }

  init();
})();
