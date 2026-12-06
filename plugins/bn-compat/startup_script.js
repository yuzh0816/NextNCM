// BetterNCM compatibility shim for the NextNCM injection chain.
//
// The native payload installs window.betterncm_native from its render process
// handler. With this injection chain the renderer side of the payload is not
// available, so the framework's plugin scan and the manager UI throw on the
// very first betterncm_native access and never mount.
//
// Everything the framework and the plugin market need from the bridge is file
// access plus a version string, and the payload already exposes all of it over
// its local HTTP API. This script shims the missing object (only when the real
// one is absent) with the same signatures, using synchronous XHR because the
// native calls are synchronous in the original implementation.
//
// This script is written to be re-run safely: the client reloads the page (and
// re-injects startup scripts) on "重载插件" and on internal navigation, and the
// entry button must be re-pinned every time, even when the bridge already
// exists.
(function () {
  'use strict';

  // The plugin market's built-in sources (raw.gitcode.com, raw.githubusercontent
  // .com, github.com/.../raw, bncm-plugin.microblock.cc) are unreachable or
  // return 403 from this network, which makes the market page show "加载失败".
  // Rewrite those requests to a mirror that does serve the same packed-plugin
  // repository, with one fallback.
  var MIRRORS = [
    'https://ncm.enlysure.com/',
    'https://ghfast.top/https://raw.githubusercontent.com/BetterNCM/BetterNCM-Packed-Plugins/master/'
  ];
  var DEAD_SOURCES = [
    /^https:\/\/raw\.gitcode\.com\/intensity\/bncm-plugin-packed\/raw\/master\//,
    /^https:\/\/raw\.githubusercontent\.com\/BetterNCM\/BetterNCM-Packed-Plugins\/master\//,
    /^https:\/\/github\.com\/BetterNCM\/BetterNCM-Packed-Plugins\/raw\/master\//,
    /^https:\/\/bncm-plugin\.microblock\.cc\//
  ];

  var BUTTON_SIZE = 20;
  var REPIN_INTERVAL_MS = 600;
  // Marks the entry node this script currently owns. The framework keeps
  // inserting fresh clones, so "which node is mine" cannot be inferred from the
  // document order.
  var PINNED_ATTR = 'data-bncompat-pinned';

  // Temporary diagnostics: dump what the page actually sees (bridge shape, error
  // events, manager presence) through the payload's own write_file_text route.
  var DIAG_LOG = [];
  function diag(tag, extra) {
    try {
      if (typeof BETTERNCM_API_PATH === 'undefined' ||
          typeof BETTERNCM_API_KEY === 'undefined') {
        return;
      }
      var info = {
        tag: tag,
        at: Math.round(performance.now()),
        url: String(location.href),
        ready: document.readyState,
        nativeType: typeof window.betterncm_native,
        nativeKeys: window.betterncm_native ? Object.keys(window.betterncm_native) : null,
        hasNativePlugin: !!(window.betterncm_native && window.betterncm_native.native_plugin),
        hasFs: !!(window.betterncm_native && window.betterncm_native.fs),
        autoUpdateBlocked: window.__bnAutoUpdateBlocked === true,
        nativeHardened: window.__bnNativeHardened === true,
        buttonRect: (function () {
          try {
            var b = document.querySelector('[title="BetterNCM"]');
            if (!b) return null;
            var r = b.getBoundingClientRect();
            return [Math.round(r.left), Math.round(r.top),
                    Math.round(r.width), Math.round(r.height)];
          } catch (e) {
            return 'error: ' + e;
          }
        })(),
        registeredApis: (function () {
          try {
            var np = window.betterncm_native && window.betterncm_native.native_plugin;
            if (!np || typeof np.getRegisteredAPIs !== 'function') return null;
            return np.getRegisteredAPIs();
          } catch (e) {
            return 'error: ' + e;
          }
        })(),
        managers: document.querySelectorAll('.better-ncm-manager').length,
        buttons: document.querySelectorAll('[title="BetterNCM"]').length,
        entryRow: (function () {
          // [top offset inside the icon bar, visible entries, framework copies]
          try {
            var bar = document.querySelector('[class^="IconBar_"]');
            var all = document.querySelectorAll(
              '[title="BetterNCM"], [data-bncompat-entry]');
            var visible = 0;
            var top = null;
            for (var i = 0; i < all.length; i++) {
              var r = all[i].getBoundingClientRect();
              if (r.width > 0 && r.height > 0) {
                visible++;
                if (top === null) {
                  top = Math.round(r.top - (bar ? bar.getBoundingClientRect().top : 0));
                }
              }
            }
            return [top, visible,
                    document.querySelectorAll('[title="BetterNCM"]').length];
          } catch (e) {
            return 'error: ' + e;
          }
        })(),
        pluginsInDom: document.querySelectorAll('.better-ncm-plugin-item').length,
        errors: DIAG_LOG.slice(0, 8),
        extra: extra || null
      };
      fetch(BETTERNCM_API_PATH + '/fs/write_file_text?path=' +
            encodeURIComponent('C:/betterncm/bncompat-diag.txt'), {
        method: 'POST',
        headers: { BETTERNCM_API_KEY: BETTERNCM_API_KEY },
        body: JSON.stringify(info, null, 1)
      });
    } catch (e) { /* diagnostics must never break the page */ }
  }
  try {
    window.addEventListener('error', function (e) {
      DIAG_LOG.push('error: ' + (e && e.message) + ' @' + (e && e.filename) + ':' + (e && e.lineno));
    });
    window.addEventListener('unhandledrejection', function (e) {
      var r = e && e.reason;
      DIAG_LOG.push('rejection: ' + (r && (r.stack || r.message) || String(r)));
    });
    var origErr = console.error;
    console.error = function () {
      try {
        DIAG_LOG.push('console.error: ' + Array.prototype.join.call(arguments, ' '));
      } catch (e) { /* ignore */ }
      return origErr.apply(console, arguments);
    };
  } catch (e) { /* ignore */ }


  function installMirrorRewrite() {
    if (!window.fetch || window.fetch.__bnCompatMirrored) {
      return;
    }
    var original = window.fetch;
    var mirrored = function (input, init) {
      var url = typeof input === 'string' ? input : (input && input.url);
      var target = url;
      if (typeof url === 'string') {
        for (var i = 0; i < DEAD_SOURCES.length; i++) {
          if (DEAD_SOURCES[i].test(url)) {
            target = url.replace(DEAD_SOURCES[i], MIRRORS[0]);
            break;
          }
        }
      }
      var first = target === url
        ? original.call(window, input, init)
        : original.call(window, target, init);
      if (target === url) {
        return first;
      }
      // Fall back to the second mirror when the first one is unreachable.
      return first.catch(function (error) {
        if (error && error.name === 'AbortError') {
          throw error;
        }
        var retry = url;
        for (var k = 0; k < DEAD_SOURCES.length; k++) {
          retry = retry.replace(DEAD_SOURCES[k], MIRRORS[1]);
        }
        return original.call(window, retry, init);
      });
    };
    mirrored.__bnCompatMirrored = true;
    window.fetch = mirrored;
  }

  function mirrorUrl(url) {
    if (typeof url !== 'string' || url === '') {
      return url;
    }
    for (var i = 0; i < DEAD_SOURCES.length; i++) {
      if (DEAD_SOURCES[i].test(url)) {
        return url.replace(DEAD_SOURCES[i], MIRRORS[0]);
      }
    }
    return url;
  }

  // The market builds each cover as `plugin.source + plugin.preview` and feeds it
  // to `background-image: url(...)`, so covers point straight at the dead source
  // host and every tile stays empty ("无法预览"). The JSON itself must keep the
  // relative path (the page concatenates it), so fix the URLs where they end up
  // instead: in inline styles and in <img> elements.
  var URL_IN_STYLE = /url\((['"]?)([^'")]+)\1\)/g;
  function fixMedia() {
    var nodes = document.querySelectorAll('[style*="url("]');
    for (var i = 0; i < nodes.length; i++) {
      var style = nodes[i].getAttribute('style');
      if (!style || style.indexOf('url(') === -1) {
        continue;
      }
      var fixed = style.replace(URL_IN_STYLE, function (match, quote, url) {
        var target = mirrorUrl(url);
        return target === url ? match : 'url(' + quote + target + quote + ')';
      });
      if (fixed !== style) {
        nodes[i].setAttribute('style', fixed);
      }
    }
    var images = document.images;
    for (var j = 0; j < images.length; j++) {
      var src = images[j].getAttribute('src');
      var rewritten = mirrorUrl(src);
      if (src && rewritten !== src) {
        images[j].setAttribute('src', rewritten);
      }
    }
  }

  function apiGet(path, query) {
    var api = typeof BETTERNCM_API_PATH === 'string' ? BETTERNCM_API_PATH : null;
    if (!api) {
      return null;
    }
    try {
      var xhr = new XMLHttpRequest();
      xhr.open('GET', api + path + (query ? '?' + query : ''), false);
      xhr.setRequestHeader('BETTERNCM_API_KEY',
        typeof BETTERNCM_API_KEY === 'string' ? BETTERNCM_API_KEY : '');
      xhr.send(null);
      return xhr.status === 200 ? xhr.responseText : null;
    } catch (e) {
      return null;
    }
  }

  function installNativeBridge() {
    if (window.betterncm_native || typeof BETTERNCM_API_PATH !== 'string') {
      return;
    }

    function encode(path) {
      return 'path=' + encodeURIComponent(String(path));
    }

    // The payload resolves relative paths against the data directory itself, so
    // "./plugins_runtime" and "plugins_runtime" both work; absolute paths are
    // passed through untouched.
    function apiPath(path) {
      return String(path).replace(/^\.\//, '');
    }

    var datapath = null;
    function getDatapath() {
      if (datapath === null) {
        var text = apiGet('/app/datapath');
        datapath = text ? text.replace(/\//g, '\\') : '';
      }
      return datapath;
    }

    window.betterncm_native = {
      app: {
        version: function () {
          // Only ever displayed in the manager header.
          return '1.3.4';
        },
        datapath: function () {
          return getDatapath();
        },
        ncmpath: function () {
          return '';
        },
        restart: function () {
          try {
            location.reload();
          } catch (e) { /* ignore */ }
        },
        reloadIgnoreCache: function () {
          try {
            location.reload();
          } catch (e) { /* ignore */ }
        },
        auto_update: function () {
          return Promise.resolve(false);
        }
      },
      fs: {
        exists: function (path) {
          return apiGet('/fs/exists', encode(apiPath(path))) === 'true';
        },
        readDir: function (path) {
          var text = apiGet('/fs/read_dir', encode(apiPath(path)));
          if (!text) {
            return [];
          }
          try {
            var list = JSON.parse(text);
            return Array.isArray(list) ? list : [];
          } catch (e) {
            return [];
          }
        },
        readFileText: function (path) {
          var text = apiGet('/fs/read_file_text', encode(apiPath(path)));
          return text === null ? '' : text;
        },
        getProperties: function (path) {
          // The market only uses this for a size/date display.
          return {
            size: 0,
            creationTime: 0,
            lastAccessTime: 0,
            lastWriteTime: 0,
            exists: apiGet('/fs/exists', encode(apiPath(path))) === 'true'
          };
        },
        watchDirectory: function () {
          // Development-only feature (hot reload); nothing to watch here.
          return 0;
        }
      }
    };
  }

  // ---------------------------------------------------------------------------
  // Entry button.
  //
  // The 3.x header is a wrapping flex bar whose icon row is exactly filled by
  // three 20px badges, so the node the framework appends inside the settings
  // badge either wraps onto a second row or pushes the window buttons aside.
  // Take the node out of the client's layout entirely (parent = <body>,
  // position:fixed) and pin it into the free gap between the skin badge and the
  // window-button group. Re-applied on a timer because the client re-renders the
  // header and re-injects this script on reloads.
  // ---------------------------------------------------------------------------
  function buttons() {
    return document.querySelectorAll('[title="BetterNCM"]');
  }

  function bindFallback(button) {
    if (button.dataset.bnCompatBound === '1') {
      return;
    }
    button.dataset.bnCompatBound = '1';
    // Fallback only: ask the framework's own button first (it sits inside the
    // React root, so it still has its listener), then check whether the panel
    // actually changed. If it did not, this node's click was a no-op and we do
    // the toggle ourselves.
    button.addEventListener('click', function () {
      var source = window.__bnEntrySource;
      var manager = document.querySelector('.better-ncm-manager');
      var openBefore = manager ? manager.classList.contains('ncmm-show') : null;
      if (source && typeof source.click === 'function') {
        try {
          source.click();
        } catch (e) { /* ignore */ }
      }
      if (manager === null) {
        return;
      }
      setTimeout(function () {
        var current = document.querySelector('.better-ncm-manager');
        if (!current) {
          return;
        }
        if (current.classList.contains('ncmm-show') !== openBefore) {
          return; // the framework handled it
        }
        var main = document.querySelector('.right-container, section.g-mn');
        if (openBefore) {
          current.classList.remove('ncmm-show');
          if (main) {
            main.style.display = '';
          }
        } else {
          current.classList.add('ncmm-show');
          if (main) {
            main.style.display = 'none';
          }
        }
      }, 40);
    });
  }

  var ENTRY_ID = 'bn-compat-entry';
  var ENTRY_STYLE_ID = 'bn-compat-entry-style';

  function ensureEntryStyle() {
    if (document.getElementById(ENTRY_STYLE_ID)) {
      return;
    }
    var css = document.createElement('style');
    css.id = ENTRY_STYLE_ID;
    css.textContent =
      '#' + ENTRY_ID + '{cursor:pointer;opacity:.88;transition:opacity .12s ease;' +
      'display:flex;align-items:center;justify-content:center;position:static;' +
      'padding:0;margin:0;flex:0 0 auto}' +
      '#' + ENTRY_ID + ':hover{opacity:1}' +
      '#' + ENTRY_ID + ' svg{display:block}';
    (document.head || document.documentElement).appendChild(css);
  }

  // Our own node: the framework keeps re-inserting its clones, so a node it does
  // not know about is the only thing that stays where we put it.
  function ensureEntry() {
    ensureEntryStyle();
    var node = document.getElementById(ENTRY_ID);
    if (node) {
      return node;
    }
    node = document.createElement('span');
    node.id = ENTRY_ID;
    node.setAttribute('role', 'button');
    node.setAttribute('aria-label', 'BetterNCM');
    node.setAttribute('data-bncompat-entry', '1');
    node.innerHTML = ICON_SVG;
    bindFallback(node);
    return node;
  }

  // Hides the framework's own entry and hands its click listener to our node.
  // Pure DOM bookkeeping, no layout reads.
  function adoptButton() {
    var group = document.querySelector('[class^="MiniModeIconBar_"]');
    if (!group) {
      return null; // header not rendered yet
    }
    var list = buttons();
    var source = null;
    for (var i = 0; i < list.length; i++) {
      if (list[i].getAttribute(PINNED_ATTR) !== '1') {
        source = list[i];
        break;
      }
    }
    if (source) {
      // A new clone appeared: retire the one hidden before, hide this one too.
      for (var k = 0; k < list.length; k++) {
        var old = list[k];
        if (old !== source) {
          old.style.display = 'none';
          old.removeAttribute(PINNED_ATTR);
        }
      }
      source.setAttribute(PINNED_ATTR, '1');
      source.style.display = 'none';
    } else {
      for (var j = 0; j < list.length; j++) {
        if (list[j].getAttribute(PINNED_ATTR) === '1') {
          source = list[j];
          break;
        }
      }
      if (!source) {
        return null;
      }
    }
    window.__bnEntrySource = source;

    var entry = ensureEntry();
    // Last child of the mail/settings/skin group: the group's own flex gap and the
    // ":last-child has no margin" rule then give this node exactly the same
    // spacing as its neighbours.
    if (entry.parentElement !== group || entry.nextElementSibling !== null) {
      var ops0 = document.querySelector('[class*="WindowOpBar"]');
      if (ops0 && (typeof window.__bnRowAnchor !== 'number' ||
          !isFinite(window.__bnRowAnchor))) {
        // Remember the row width before the entry is appended (diagnostics).
        window.__bnRowAnchor = ops0.getBoundingClientRect().right;
      }
      group.appendChild(entry);
    }
    return entry;
  }

  // Matches the neighbouring icon boxes; reads layout, so it only runs when the
  // header (or the window) changed.
  function positionButton(entry) {
    if (!entry || !entry.parentElement) {
      return false;
    }
    var size = BUTTON_SIZE;
    var neighbour = entry.previousElementSibling;
    if (neighbour) {
      var r = neighbour.getBoundingClientRect();
      if (r.height >= 10 && r.height <= 40) {
        size = Math.round(r.height);
      }
    }
    entry.style.width = size + 'px';
    entry.style.height = size + 'px';
    var svg = entry.querySelector('svg');
    if (svg) {
      svg.style.width = size + 'px';
      svg.style.height = size + 'px';
    }
    decorateEntry(entry, document.querySelector('[class^="IconBar_"]'));
    reserveRowSpace(entry);
    return true;
  }

  // The header is a fixed 9-column grid whose last column is 200 px wide — it
  // was sized for exactly three icons plus the window buttons. The entry adds
  // one more 20 px icon plus its 15 px gap, so lend that width to the last column
  // and take it from the flexible user-info column: everything else stays put and
  // the window buttons keep the exact position they had before the entry existed.
  function reserveRowSpace(entry) {
    var group = entry && entry.parentElement;
    var bar = group && group.parentElement;
    var row = bar && bar.parentElement;
    if (!row) {
      return;
    }
    if (row.getAttribute('data-bncompat-row') === String(row.clientWidth)) {
      return;
    }
    row.style.gridTemplateColumns = '';
    var cols = (window.getComputedStyle(row).gridTemplateColumns || '').split(' ');
    if (cols.length < 5) {
      return;
    }
    var previous = entry.previousElementSibling;
    var gap = parseFloat(window.getComputedStyle(group).columnGap) || 0;
    var margin = previous
      ? parseFloat(window.getComputedStyle(previous).marginRight) || 0 : 0;
    var extra = entry.offsetWidth + gap + margin;
    var takeFrom = cols.length - 3; // flexible user-info column
    var giveTo = cols.length - 1;   // the icon bar column
    var from = parseFloat(cols[takeFrom]);
    var to = parseFloat(cols[giveTo]);
    if (!isFinite(from) || !isFinite(to) || from - extra < 120) {
      return;
    }
    cols[takeFrom] = (from - extra) + 'px';
    cols[giveTo] = (to + extra) + 'px';
    row.style.gridTemplateColumns = cols.join(' ');
    row.setAttribute('data-bncompat-row', String(row.clientWidth));
  }

  function pinButton() {
    return positionButton(adoptButton());
  }



  // 24x24 bolt, hollow like the client's own header icons: thin stroke,
  // currentColor, and an inline fill:none so the page's `svg { fill: currentColor }`
  // rule cannot turn it into a solid blob.
  var ICON_SVG = '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" ' +
    'fill="none" stroke="currentColor" stroke-width="1.5" ' +
    'stroke-linecap="round" stroke-linejoin="round" style="fill:none">' +
    '<path d="M13.2 3 6 13.6h4.9L9.8 21l7.9-10.6h-5z" fill="none"/>' +
    '</svg>';

  // Copies the colour of a real header icon so the entry follows the theme, and
  // keeps the divider between the icon row and the window buttons invisible
  // without reclaiming its box (otherwise the window buttons shift left).
  function decorateEntry(entry, bar) {
    // Sample an actual icon (an <svg>, or the .cmd-icon span that colours it):
    // the wrapper divs around them inherit the page text colour, not the icon
    // grey, which is what made the entry look black next to its neighbours.
    var sample = null;
    if (bar) {
      sample = bar.querySelector('.cmd-icon svg') ||
               bar.querySelector('.cmd-icon');
    }
    if (!sample) {
      sample = entry.previousElementSibling;
    }
    if (sample) {
      var cs = window.getComputedStyle(sample);
      if (cs.color) {
        entry.style.color = cs.color;
      }
      var svg = entry.querySelector('svg');
      var path = entry.querySelector('svg path');
      // Hollow like the neighbours: outline only, colour inherited via
      // currentColor. The inline fill:none must win over the page's own
      // `svg { fill: currentColor }` rule, otherwise the glyph turns solid.
      if (svg) {
        svg.style.fill = 'none';
        svg.style.stroke = 'currentColor';
        svg.style.display = 'block';
      }
      if (path) {
        path.style.fill = 'none';
        path.style.stroke = 'currentColor';
        var stroke = parseFloat(cs.strokeWidth);
        if (!(stroke > 0 && stroke < 4)) {
          stroke = 1.5;
        }
        // The viewBox is 24 and the box is ~20 px: scale the stroke so the drawn
        // line keeps the weight of the neighbouring icons.
        var box = entry.getBoundingClientRect().width || 20;
        path.style.strokeWidth = (stroke * 24 / box).toFixed(2);
      }
    }
    if (bar) {
      var dividers = bar.querySelectorAll("[class^=Divider_]");
      for (var d = 0; d < dividers.length; d++) {
        dividers[d].style.visibility = "hidden";
      }
    }
  }

  function startButtonKeeper() {
    if (window.__bnCompatKeeper) {
      return;
    }
    window.__bnCompatKeeper = true;
    pinButton();
    fixMedia();
    // Coalesce DOM churn: the client re-renders the header constantly (hover,
    // theme, playback), and every new clone has to be adopted right away —
    // otherwise the entry visibly jumps back into the second row until the
    // 600 ms timer runs. Adoption is layout-free; only a fresh clone triggers a
    // geometry read.
    var scheduled = false;
    function schedulePin() {
      if (scheduled) {
        return;
      }
      scheduled = true;
      setTimeout(function () {
        scheduled = false;
        var adopted = adoptButton();
        if (adopted) {
          positionButton(adopted);
        }
        fixMedia();
      }, 40);
    }
    setInterval(pinButton, REPIN_INTERVAL_MS);
    window.addEventListener('resize', pinButton);
    // The header mounts late and is replaced on navigation; catch both without
    // relying on the timer alone. childList only: our own style writes must not
    // feed the observer, and one clone per render already triggers it.
    try {
      var observer = new MutationObserver(schedulePin);
      observer.observe(document.body || document.documentElement, {
        childList: true,
        subtree: true
      });
    } catch (e) { /* keep the timer */ }
    window.addEventListener('load', schedulePin);
    window.addEventListener('DOMContentLoaded', schedulePin);
    if (document.readyState !== 'loading') {
      schedulePin();
    }
  }

  // The payload exposes betterncm_native.app.auto_update to page code, and the
  // framework calls it on every main frame. It starts a detached thread that
  // downloads plugin updates and removes/replaces files under
  // %LOCALAPPDATA%\BetternCM\plugins, i.e. the exact files the browser process
  // is reading at the same time. Its error path throws again from *inside* a
  // catch block (util::FetchWebContent), and an exception escaping that thread
  // terminates the renderer (exit 0xC0000409, "云音乐进程崩溃"). Plugin
  // maintenance belongs to the browser process, so disable the call here — this
  // runs before the framework's async init can reach it.
  function neutralizeAutoUpdate() {
    var bridge = window.betterncm_native;
    if (!bridge || !bridge.app || typeof bridge.app.auto_update !== 'function') {
      return false;
    }
    var blocked = function () { return null; };
    var patched = false;
    try {
      bridge.app.auto_update = blocked;
      patched = bridge.app.auto_update === blocked;
    } catch (e) {
      patched = false;
    }
    if (!patched) {
      try {
        Object.defineProperty(bridge.app, 'auto_update', {
          value: blocked,
          writable: true,
          configurable: true,
          enumerable: true
        });
        patched = bridge.app.auto_update === blocked;
      } catch (e) {
        patched = false;
      }
    }
    return patched;
  }

  // InfLink-rs drives its Rust backend (backend.dll) through
  // betterncm_native.native_plugin.call, and the payload executes those calls
  // synchronously *on the JS thread* (v2_v8NativeCalls.cpp: api->function(args)).
  // Its backend blocks inside `initialize`/`terminate`, so one click on the
  // plugin's panel freezes the whole renderer — window becomes unresponsive,
  // 11444 never opens, AMLL keeps waiting. A plugin must not be able to hang the
  // shell, so drop exactly those two calls and let everything else through.
  var HANGING_NATIVE_CALLS = {
    'inflink.initialize': true,
    'inflink.terminate': true
  };
  function hardenNativePlugin() {
    var bridge = window.betterncm_native;
    var plugin = bridge && bridge.native_plugin;
    if (!plugin || typeof plugin.call !== 'function' ||
        plugin.__bnCompatHardened) {
      return false;
    }
    var original = plugin.call;
    var patched = function (name) {
      if (HANGING_NATIVE_CALLS[name]) {
        try {
          console.warn('[BN Compat] blocked a native call that hangs this ' +
            'process:', name);
        } catch (e) { /* ignore */ }
        return '';
      }
      return original.apply(this, arguments);
    };
    try {
      plugin.call = patched;
    } catch (e) { /* fall through to defineProperty */ }
    if (plugin.call !== patched) {
      try {
        Object.defineProperty(plugin, 'call', {
          value: patched,
          writable: true,
          configurable: true,
          enumerable: true
        });
      } catch (e) { return false; }
    }
    plugin.__bnCompatHardened = plugin.call === patched;
    return plugin.__bnCompatHardened;
  }

  // The shim is installed once per context (it must exist before the framework's
  // async init reaches its first native call); the button keeper always runs.
  try {
    window.__bnAutoUpdateBlocked = neutralizeAutoUpdate();
  } catch (e) {
    window.__bnAutoUpdateBlocked = false;
  }
  try {
    window.__bnNativeHardened = hardenNativePlugin();
  } catch (e) {
    window.__bnNativeHardened = false;
  }
  try {
    installMirrorRewrite();
  } catch (e) { /* keep going */ }
  try {
    installNativeBridge();
  } catch (e) { /* keep going */ }
  try {
    startButtonKeeper();
  } catch (e) { /* keep going */ }

  diag('boot');
  setTimeout(function () { diag('t+1200'); }, 1200);
  setTimeout(function () { diag('t+4000'); }, 4000);
})();
