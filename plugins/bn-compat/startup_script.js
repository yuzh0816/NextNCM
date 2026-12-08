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
        scriptSrcs: (function () {
          try {
            var out = [];
            var tags = document.querySelectorAll('script[src]');
            for (var i = 0; i < tags.length; i++) out.push(String(tags[i].src).slice(-80));
            return out;
          } catch (e) { return 'error: ' + e; }
        })(),
        bnResources: (function () {
          try {
            var list = performance.getEntriesByType('resource').map(function (e) { return e.name; });
            return list.filter(function (u) {
              return /betterncm|plugins_runtime|[.]plugin/i.test(u);
            }).slice(0, 20);
          } catch (e) { return 'error: ' + e; }
        })(),
        pluginsInDom: document.querySelectorAll('.better-ncm-plugin-item').length,
        marketTheme: (function () {
          // bytes of the injected manager/market stylesheet; 0 means the theme
          // did not get into the document
          try {
            var s = document.getElementById('bn-compat-market-theme');
            return s ? String(s.textContent || '').length : 0;
          } catch (e) { return 'error: ' + e; }
        })(),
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


  // NetEase Cloud Music 3.1 look for the manager page + plugin market.
  // The hosting styles come from the packed framework and the market plugin, so
  // this is a plain override layer scoped to .better-ncm-manager.
  var MARKET_CSS = `
/* bn-compat market theme: NetEase Cloud Music 3.1 look for the BetterNCM manager
   page and the plugin market. Scope is .better-ncm-manager, so nothing here can
   leak into the client's own UI. Rules use !important because the hosting styles
   come from the packed framework and the market plugin, and their specificity is
   not under our control. */

/* ---- page shell ------------------------------------------------------- */
.better-ncm-manager {
  background: #fff !important;
  color: #333 !important;
  font-family: inherit !important;
}
/* Kill the plugin's animations, and disable transitions globally: a blanket
   transition-duration made every style recalc in here schedule a transition,
   which is what made the sidebar and the filter row feel sticky. Only the few
   elements that should fade get an explicit transition below. */
.better-ncm-manager *,
.better-ncm-manager *::before,
.better-ncm-manager *::after {
  transition-property: none !important;
  animation-duration: 0s !important;
  animation-delay: 0s !important;
  animation-iteration-count: 1 !important;
}
.better-ncm-manager .plugin-btn,
.better-ncm-manager .plugin-item,
.better-ncm-manager .plugin-item-preview,
.better-ncm-manager .plugin-action-button,
.better-ncm-manager .plugin-market-filter-category button,
.better-ncm-manager .plugin-market-filter-sort > button,
.better-ncm-manager .bncm-mgr-btns a,
.better-ncm-manager .m-tool .itm,
.better-ncm-manager .bncm-dep-badge {
  transition-property: background-color, color, border-color, opacity, box-shadow !important;
  transition-duration: .15s !important;
  transition-timing-function: ease-out !important;
}
.better-ncm-manager ::-webkit-scrollbar { width: 6px; height: 6px; background: transparent; }
.better-ncm-manager ::-webkit-scrollbar-thumb { background: rgba(0, 0, 0, .14); border-radius: 3px; }
.better-ncm-manager ::-webkit-scrollbar-thumb:hover { background: rgba(0, 0, 0, .26); }
.better-ncm-manager ::-webkit-scrollbar-track { background: transparent; }

/* ---- header: avatar + name on the left, actions as ghost buttons ---------- */
.better-ncm-manager .bncm-mgr-header {
  align-items: center !important;
  padding: 18px 0 14px !important;
  gap: 0 !important;
}
.better-ncm-manager .bncm-mgr-header > img {
  width: 48px !important;
  height: 48px !important;
  border-radius: 12px !important;
  margin-right: 14px !important;
  box-shadow: 0 1px 2px rgba(0, 0, 0, .06) !important;
}
.better-ncm-manager .bncm-mgr-header h1 {
  font-size: 19px !important;
  font-weight: 600 !important;
  line-height: 24px !important;
  color: #222 !important;
  margin: 0 0 6px !important;
  display: flex !important;
  align-items: baseline !important;
  gap: 7px !important;
  letter-spacing: .2px !important;
}
.better-ncm-manager .bncm-mgr-header h1 span {
  font-size: 12px !important;
  font-weight: 400 !important;
  color: #aaa !important;
  opacity: 1 !important;
}
/* the actions are text buttons: no frame until the pointer is on them */
.better-ncm-manager .bncm-mgr-btns {
  display: flex !important;
  flex-wrap: wrap !important;
  align-items: center !important;
  gap: 0 !important;
  margin-left: -10px !important;
}
.better-ncm-manager .bncm-mgr-btns .button-item {
  height: 26px !important;
  padding: 0 10px !important;
  border-radius: 13px !important;
  border: 0 !important;
  background: transparent !important;
  color: #666 !important;
  font-size: 13px !important;
  line-height: 26px !important;
  white-space: nowrap !important;
  box-shadow: none !important;
  transition-property: background-color, color !important;
  transition-duration: .15s !important;
}
.better-ncm-manager .bncm-mgr-btns .button-item:hover {
  background: #f2f2f2 !important;
  color: #111 !important;
}
.better-ncm-manager .bncm-mgr-btns .button-item:active {
  background: #ececec !important;
}
/* the last one is a state, not an action: a grey label with a status dot */
.better-ncm-manager .bncm-mgr-btns .button-item:last-child {
  display: inline-flex !important;
  align-items: center !important;
  background: transparent !important;
  color: #aaa !important;
  cursor: default !important;
  pointer-events: none !important;
  padding-left: 14px !important;
}
.better-ncm-manager .bncm-mgr-btns .button-item:last-child::before {
  content: "" !important;
  width: 5px !important;
  height: 5px !important;
  border-radius: 50% !important;
  background: #3ecf6e !important;
  margin-right: 6px !important;
  flex: 0 0 auto !important;
}
/* the two round tools on the far right */
.better-ncm-manager .m-tool {
  display: flex !important;
  gap: 2px !important;
  margin-left: auto !important;
}
.better-ncm-manager .m-tool .itm {
  width: 30px !important;
  height: 30px !important;
  border-radius: 15px !important;
  display: flex !important;
  align-items: center !important;
  justify-content: center !important;
  color: #999 !important;
  fill: #999 !important;
  background: transparent !important;
  transition-property: background-color, color, fill !important;
  transition-duration: .15s !important;
}
.better-ncm-manager .m-tool .itm:hover {
  background: #f2f2f2 !important;
  color: #333 !important;
  fill: #333 !important;
}

/* ---- left plugin list ------------------------------------------------- */
.better-ncm-manager .loaded-plugins-list {
  width: 200px !important;
  padding: 2px 12px 16px 0 !important;
  border-right: 1px solid #f0f0f0 !important;
}
.better-ncm-manager .plugin-btn {
  height: 34px !important;
  padding: 0 10px !important;
  border-radius: 8px !important;
  display: flex !important;
  align-items: center !important;
  font-size: 13px !important;
  color: #666 !important;
  cursor: pointer !important;
}
.better-ncm-manager .plugin-btn:hover { background: #f7f7f7 !important; color: #333 !important; }
.better-ncm-manager .plugin-btn.selected {
  background: #f4f4f4 !important;
  color: #333 !important;
  font-weight: 600 !important;
}
.better-ncm-manager .plugin-list-name {
  overflow: hidden !important;
  text-overflow: ellipsis !important;
  white-space: nowrap !important;
}
.better-ncm-manager .plugin-uninstall-btn {
  opacity: 0 !important;
  color: #bbb !important;
  margin-left: auto !important;
}
.better-ncm-manager .plugin-btn:hover .plugin-uninstall-btn { opacity: 1 !important; }
.better-ncm-manager .plugin-uninstall-btn:hover { color: #ec4141 !important; }
.better-ncm-manager .plugin-btn-disabled {
  opacity: .4 !important;
  pointer-events: none !important;
}

/* ---- market: filter row ---------------------------------------------- */
.better-ncm-manager .plugin-market-root { width: 100% !important; }
.better-ncm-manager .plugin-market-filters {
  margin: 0 0 14px !important;
  padding: 0 !important;
  align-items: center !important;
}
.better-ncm-manager .plugin-market-filter-category {
  min-width: 0 !important;
  display: flex !important;
  align-items: center !important;
  gap: 18px !important;
}
.better-ncm-manager .plugin-market-filters .plugin-market-filter-category button {
  margin: 0 !important;
  padding: 4px 0 6px !important;
  font-size: 15px !important;
  font-weight: 400 !important;
  color: #666 !important;
  opacity: 1 !important;
  transform: none !important;
  background: transparent !important;
  position: relative !important;
}
.better-ncm-manager .plugin-market-filters .plugin-market-filter-category button:hover {
  color: #333 !important;
}
.better-ncm-manager .plugin-market-filters .plugin-market-filter-category button.active {
  color: #333 !important;
  font-weight: 600 !important;
  transform: none !important;
}
/* the plugin paints a 4 px red bar with left/right animation through ::before;
   reuse the pseudo element for a flat 2 px indicator */
.better-ncm-manager .plugin-market-filters .plugin-market-filter-category button::before {
  content: "" !important;
  display: block !important;
  position: absolute !important;
  left: 0 !important;
  right: 100% !important;
  bottom: 0 !important;
  height: 2px !important;
  border-radius: 1px !important;
  background: transparent !important;
  transform: none !important;
}
.better-ncm-manager .plugin-market-filters .plugin-market-filter-category button.active::before {
  right: 0 !important;
  background: #ec4141 !important;
}
.better-ncm-manager .plugin-market-filters .plugin-market-filter-category button.has-update::after {
  width: 5px !important;
  height: 5px !important;
  right: -7px !important;
  top: 3px !important;
  background: #ec4141 !important;
}
.better-ncm-manager .plugin-market-filters .plugin-market-filter-category button.settings {
  position: static !important;
  width: 18px !important;
  height: 18px !important;
  padding: 0 !important;
  margin-left: 4px !important;
  fill: #999 !important;
  opacity: 1 !important;
  transform: none !important;
}
.better-ncm-manager .plugin-market-filters .plugin-market-filter-category button.settings:hover {
  fill: #333 !important;
}

/* ---- filter row: the search field and the four sort chips read as one row of
   round 30px targets on the same baseline. The selected chip is a light red pill
   with a red icon instead of a solid red block, which is how the client marks a
   chosen filter; the search field is the same grey circle and grows into a field
   on focus. ---- */
.better-ncm-manager .plugin-market-filters .plugin-market-filter-search {
  position: relative !important;
  height: 30px !important;
  width: 30px !important;
  border-radius: 15px !important;
  border: 0 !important;
  background: #f5f5f5 !important;
  margin: 0 2px 0 0 !important;
  padding: 0 !important;
  overflow: hidden !important;
  cursor: text !important;
  transition-property: width, background-color !important;
  transition-duration: .18s !important;
}
.better-ncm-manager .plugin-market-filters .plugin-market-filter-search.filled,
.better-ncm-manager .plugin-market-filter-search:focus-within {
  width: 190px !important;
  background: #f2f2f2 !important;
}
.better-ncm-manager .plugin-market-filters .plugin-market-filter-search > input {
  position: absolute !important;
  left: 0 !important;
  top: 0 !important;
  right: 0 !important;
  bottom: 0 !important;
  width: 100% !important;
  height: 100% !important;
  margin: 0 !important;
  border: 0 !important;
  background: transparent !important;
  font-size: 13px !important;
  color: #333 !important;
  padding: 0 10px 0 29px !important;
  cursor: text !important;
}
.better-ncm-manager .plugin-market-filters .plugin-market-filter-search > input::placeholder {
  color: #aaa !important;
}
.better-ncm-manager .plugin-market-filters .plugin-market-filter-search > svg {
  position: absolute !important;
  width: 14px !important;
  height: 14px !important;
  left: 9px !important;
  top: 50% !important;
  margin-top: -7px !important;
  fill: #999 !important;
  opacity: 1 !important;
  transform: none !important;
  pointer-events: none !important;
}
.better-ncm-manager .plugin-market-filter-search:focus-within > svg {
  fill: #666 !important;
}

/* the four sort chips: no group frame, no separators, no red block */
.better-ncm-manager .plugin-market-filters .plugin-market-filter-sort {
  display: flex !important;
  align-items: center !important;
  gap: 2px !important;
  max-width: none !important;
  opacity: 1 !important;
}
.better-ncm-manager .plugin-market-filters .plugin-market-filter-sort > svg {
  display: none !important;
}
.better-ncm-manager .plugin-market-filters .plugin-market-filter-sort > button,
.better-ncm-manager .plugin-market-filters .plugin-market-filter-sort > button:first-of-type,
.better-ncm-manager .plugin-market-filters .plugin-market-filter-sort > button:last-of-type {
  display: inline-flex !important;
  align-items: center !important;
  justify-content: center !important;
  width: 30px !important;
  height: 30px !important;
  padding: 0 !important;
  border: 0 !important;
  border-radius: 15px !important;
  background: transparent !important;
  box-shadow: none !important;
  opacity: 1 !important;
  color: #999 !important;
  transition-property: background-color, color !important;
  transition-duration: .15s !important;
}
.better-ncm-manager .plugin-market-filters .plugin-market-filter-sort > button:hover {
  background: #f5f5f5 !important;
  color: #666 !important;
}
.better-ncm-manager .plugin-market-filters .plugin-market-filter-sort > button.active {
  background: #fdecec !important;
  color: #ec4141 !important;
}
.better-ncm-manager .plugin-market-filters .plugin-market-filter-sort > button svg,
.better-ncm-manager .plugin-market-filters .plugin-market-filter-sort > button.active svg {
  width: 16px !important;
  height: 16px !important;
  color: inherit !important;
  fill: currentColor !important;
  transform: none !important;
}
.better-ncm-manager .plugin-market-filters .plugin-market-filter-sort > button::after {
  content: "" !important;
  opacity: 0 !important;
}

/* ---- market: cards ---------------------------------------------------- */
.better-ncm-manager .plugin-market-container {
  grid-template-columns: repeat(auto-fill, minmax(206px, 1fr)) !important;
  grid-column-gap: 18px !important;
  grid-row-gap: 20px !important;
  margin-bottom: 24px !important;
  justify-content: start !important;
}
.better-ncm-manager .plugin-item-wrapper {
  --card-height: auto;
  --card-radius: 8px;
  --actionbar-width: 0px;
}
.better-ncm-manager .plugin-item-wrapper .plugin-item {
  height: auto !important;
  display: flex !important;
  flex-direction: column !important;
  flex-wrap: nowrap !important;
  background: #fff !important;
  border: 1px solid #ededed !important;
  border-radius: 10px !important;
  padding: 8px 8px 10px !important;
  box-sizing: border-box !important;
  box-shadow: none !important;
  backdrop-filter: none !important;
  overflow: visible !important;
  margin-bottom: 0 !important;
  max-width: none !important;
}
.better-ncm-manager .plugin-item-wrapper .plugin-item .plugin-item-preview {
  height: 168px !important;
  width: 100% !important;
  border-radius: 8px !important;
  background-color: #f4f4f4 !important;
}
.better-ncm-manager .plugin-item-wrapper .plugin-item:hover .plugin-item-preview {
  filter: brightness(.95);
}
.better-ncm-manager .plugin-item-wrapper .plugin-item:hover {
  border-color: #e2e2e2 !important;
  box-shadow: 0 2px 12px rgba(0, 0, 0, .06) !important;
}
.better-ncm-manager .plugin-item-wrapper .plugin-item .plugin-item-body,
.better-ncm-manager .plugin-item-wrapper .plugin-item:hover .plugin-item-body {
  position: static !important;
  transform: none !important;
  height: auto !important;
  display: block !important;
  background: transparent !important;
  border-radius: 0 !important;
  overflow: visible !important;
  padding: 8px 2px 0 !important;
  z-index: 1 !important;
}
.better-ncm-manager .plugin-item-wrapper .plugin-item .plugin-item-body::before {
  display: none !important;
}
.better-ncm-manager .plugin-item-wrapper .plugin-item .plugin-item-body .plugin-item-info {
  padding: 0 !important;
  max-width: 100% !important;
  display: block !important;
}
.better-ncm-manager .plugin-item-wrapper .plugin-item .plugin-item-title {
  font-size: 14px !important;
  font-weight: 500 !important;
  line-height: 20px !important;
  color: #333 !important;
  overflow: hidden !important;
  text-overflow: ellipsis !important;
  white-space: nowrap !important;
}

.better-ncm-manager .plugin-item-wrapper .plugin-item .plugin-item-author {
  font-size: 12px !important;
  line-height: 18px !important;
  color: #999 !important;
  margin-top: 2px !important;
}
.better-ncm-manager .plugin-item-wrapper .plugin-item .plugin-item-author a {
  color: #999 !important;
}
.better-ncm-manager .plugin-item-wrapper .plugin-item .plugin-item-author a:hover {
  color: #333 !important;
}
.better-ncm-manager .plugin-item-wrapper .plugin-item .plugin-item-description {
  font-size: 12px !important;
  line-height: 18px !important;
  color: #999 !important;
  margin-top: 4px !important;
  display: -webkit-box !important;
  -webkit-line-clamp: 2 !important;
  -webkit-box-orient: vertical !important;
  overflow: hidden !important;
  text-overflow: ellipsis !important;
  min-height: 36px !important;
}
.better-ncm-manager .plugin-item-wrapper .plugin-item .plugin-item-metas {
  margin-top: 6px !important;
  gap: 12px !important;
  font-size: 11px !important;
  line-height: 16px !important;
  color: #bbb !important;
  display: flex !important;
  flex-wrap: wrap !important;
  align-items: center !important;
}
.better-ncm-manager .plugin-item-wrapper .plugin-item .plugin-item-metas svg {
  width: 11px !important;
  height: 11px !important;
  fill: #c8c8c8 !important;
}
.better-ncm-manager .plugin-item-wrapper .plugin-item-meta { color: #bbb !important; }

/* action buttons float on the cover, appear on hover */
/* the card now has 8px of padding, so 8px from the padding box put the buttons on
   the cover's rounded corner; 16px lands them 6px inside the cover */
.better-ncm-manager .plugin-item-wrapper .plugin-item .plugin-item-actions {
  position: absolute !important;
  top: 16px !important;
  right: 16px !important;
  height: auto !important;
  width: auto !important;
  padding: 0 !important;
  display: flex !important;
  flex-direction: row !important;
  align-items: center !important;
  justify-content: flex-end !important;
  gap: 4px !important;
  overflow: visible !important;
  background: transparent !important;
  opacity: 0 !important;
  z-index: 4 !important;
}
.better-ncm-manager .plugin-item-wrapper .plugin-item:hover .plugin-item-actions {
  opacity: 1 !important;
}
.better-ncm-manager .plugin-item-wrapper .plugin-item .plugin-item-actions .plugin-action-button,
.better-ncm-manager .plugin-item-wrapper .plugin-item:hover .plugin-action-button {
  width: 26px !important;
  height: 26px !important;
  padding: 0 !important;
  border-radius: 13px !important;
  border: none !important;
  background: #fff !important;
  box-shadow: 0 1px 4px rgba(0, 0, 0, .18) !important;
  opacity: 1 !important;
  transform: none !important;
  display: flex !important;
  align-items: center !important;
  justify-content: center !important;
  color: #666 !important;
  fill: #666 !important;
}
.better-ncm-manager .plugin-item-wrapper .plugin-item .plugin-item-actions .plugin-action-button:hover,
.better-ncm-manager .plugin-item-wrapper .plugin-item:hover .plugin-action-button:hover {
  background: #ec4141 !important;
  color: #fff !important;
  fill: #fff !important;
  transform: none !important;
}
.better-ncm-manager .plugin-action-button svg { width: 14px !important; height: 14px !important; }

/* the plugin/theme icon and the "NEW" tag in the cover's top-left corner */
.better-ncm-manager .plugin-item-wrapper .plugin-item .plugin-item-state-indicator-container,
.better-ncm-manager .plugin-item-wrapper .plugin-item .plugin-item-state-indicator {
  display: none !important;
}
/* The plugin renders a "被 xxx 依赖" strip as a sibling of the card and reveals
   it on hover with a clip-path wipe; that strip is hidden here, and the text is
   moved into a small question mark next to the title by startup_script.js
   (decorateCompatibility) where it shows up as a tooltip. */
.better-ncm-manager .plugin-item-wrapper .plugin-item-compatibility-info {
  display: none !important;
}
/* the badge itself is a real element inserted after the title by
   decorateCompatibility(), so it can be the tooltip's hover target on its own;
   the bubble escapes the title's overflow clipping because it is not its child */
.better-ncm-manager .plugin-item-wrapper .plugin-item .plugin-item-title {
  display: inline-block !important;
  vertical-align: middle !important;
  width: max-content !important;
  max-width: calc(100% - 22px) !important;
}
.better-ncm-manager .plugin-item-wrapper .plugin-item .bncm-dep-badge {
  display: inline-block !important;
  vertical-align: middle !important;
  position: relative !important;
  margin-left: 5px !important;
  width: 14px !important;
  height: 14px !important;
  border-radius: 50% !important;
  background: #f0f0f0 !important;
  color: #999 !important;
  font-size: 10px !important;
  font-weight: 400 !important;
  line-height: 14px !important;
  text-align: center !important;
  cursor: help !important;
  z-index: 6 !important;
}
.better-ncm-manager .plugin-item-wrapper .plugin-item .bncm-dep-badge:hover {
  background: #e8e8e8 !important;
  color: #666 !important;
}
.better-ncm-manager .plugin-item-wrapper .plugin-item .bncm-dep-badge::after {
  content: attr(data-tip) !important;
  position: absolute !important;
  left: -8px !important;
  top: 20px !important;
  width: max-content !important;
  max-width: 220px !important;
  padding: 5px 9px !important;
  border-radius: 6px !important;
  background: rgba(0, 0, 0, .78) !important;
  color: #fff !important;
  font-size: 11px !important;
  font-weight: 400 !important;
  line-height: 16px !important;
  white-space: normal !important;
  text-align: left !important;
  opacity: 0 !important;
  visibility: hidden !important;
  pointer-events: none !important;
  z-index: 30 !important;
  transition-property: opacity !important;
  transition-duration: .15s !important;
}
.better-ncm-manager .plugin-item-wrapper .plugin-item .bncm-dep-badge:hover::after {
  opacity: 1 !important;
  visibility: visible !important;
}
.better-ncm-manager .plugin-item-wrapper .plugin-item .plugin-item-info {
  overflow: visible !important;
}
/* the blurred copy of the cover that fades in behind the info block */
.better-ncm-manager .plugin-item-wrapper .plugin-item .plugin-item-bg {
  display: none !important;
}

/* the loading / error states are themed further down, next to the notice */
/* ---- settings panel --------------------------------------------------- */
.better-ncm-manager .plugin-market-settings {
  background: #fafafa !important;
  border-radius: 10px !important;
  padding: 14px 16px !important;
}
.better-ncm-manager .plugin-market-settings .plugin-market-settings-header {
  font-size: 15px !important;
  font-weight: 600 !important;
  color: #333 !important;
}
.better-ncm-manager .plugin-market-settings .plugin-market-settings-header .plugin-market-settings-button {
  width: 22px !important;
  height: 22px !important;
  padding: 0 !important;
  display: flex !important;
  align-items: center !important;
  justify-content: center !important;
  border: 0 !important;
  border-radius: 50% !important;
  background: transparent !important;
  color: #999 !important;
  fill: currentColor !important;
  opacity: 1 !important;
  cursor: pointer !important;
}
.better-ncm-manager .plugin-market-settings .plugin-market-settings-header .plugin-market-settings-button:hover {
  background: #efefef !important;
  color: #333 !important;
}
.better-ncm-manager .plugin-market-settings .plugin-market-settings-header .plugin-market-settings-button svg {
  width: 15px !important;
  height: 15px !important;
  fill: currentColor !important;
  color: inherit !important;
}
.better-ncm-manager .plugin-market-settings .plugin-market-settings-content {
  font-size: 13px !important;
  gap: 12px !important;
}
.better-ncm-manager .plugin-market-settings-content .plugin-market-settings-item-title {
  font-size: 13px !important;
  color: #666 !important;
}
.better-ncm-manager .plugin-market-settings .plugin-market-settings-radio { font-size: 13px !important; }
.better-ncm-manager .plugin-market-settings .plugin-market-settings-radio label span:hover,
.better-ncm-manager .plugin-market-settings .plugin-market-settings-radio label input:checked + span {
  background-color: #fdecec !important;
  color: #ec4141 !important;
}
.better-ncm-manager .plugin-market-settings .plugin-market-settings-input input {
  border: 1px solid #e5e5e5 !important;
  border-radius: 6px !important;
  background: #fff !important;
  font-size: 13px !important;
  color: #333 !important;
  padding: 5px 10px !important;
}
.better-ncm-manager .plugin-market-settings .plugin-market-settings-input input:focus {
  border-color: #ec4141 !important;
  margin: 1px !important;
}
.better-ncm-manager .plugin-market-settings-additional-source-add {
  border-radius: 14px !important;
  font-size: 13px !important;
  padding: 5px 12px !important;
  background: #f2f2f2 !important;
  color: #333 !important;
}

/* the plugin paints its text over the cover, so it sets a dark text-shadow on
   title/author/description; now that the text sits under the cover on white that
   shadow reads as a grey halo (the "washed out" look) */
.better-ncm-manager .plugin-item-wrapper .plugin-item .plugin-item-title,
.better-ncm-manager .plugin-item-wrapper .plugin-item .plugin-item-author,
.better-ncm-manager .plugin-item-wrapper .plugin-item .plugin-item-description,
.better-ncm-manager .plugin-item-wrapper .plugin-item .plugin-item-metas,
.better-ncm-manager .plugin-item-wrapper .plugin-item .plugin-item-meta {
  text-shadow: none !important;
}

/* metas: the plugin colours these for a dark cover (white at 65%), which is
   invisible on the white card background */
.better-ncm-manager .plugin-item-wrapper .plugin-item .plugin-item-metas {
  justify-content: flex-start !important;
  align-items: center !important;
  column-gap: 10px !important;
  row-gap: 4px !important;
  font-size: 11px !important;
}
.better-ncm-manager .plugin-item-wrapper .plugin-item .plugin-item-metas .plugin-item-meta {
  margin-right: 0 !important;
  opacity: 1 !important;
  color: #999 !important;
  font-size: 11px !important;
  line-height: 16px !important;
}
.better-ncm-manager .plugin-item-wrapper .plugin-item .plugin-item-metas .plugin-item-meta span {
  color: #999 !important;
  padding: 0 !important;
}
.better-ncm-manager .plugin-item-wrapper .plugin-item .plugin-item-metas .plugin-item-meta svg {
  width: 12px !important;
  height: 12px !important;
  fill: #c4c4c4 !important;
  vertical-align: -2px !important;
  margin-right: 3px !important;
}
.better-ncm-manager .plugin-item-wrapper .plugin-item .plugin-item-metas .plugin-item-version .new-version {
  color: #ec4141 !important;
  font-weight: 600 !important;
  font-size: 11px !important;
}
.better-ncm-manager .plugin-item-wrapper .plugin-item .plugin-item-incompatible-info {
  color: #ec4141 !important;
  font-size: 11px !important;
  font-weight: 600 !important;
}
.better-ncm-manager .plugin-item-wrapper .plugin-item .plugin-item-dependency-info {
  color: #5c7cfa !important;
  font-size: 11px !important;
  font-weight: 600 !important;
}

/* ---- reload notice ------------------------------------------------------
   The market pins a 50px #444 slab to the bottom-right edge of the window: it
   starts inside the sidebar, runs the full content width and sets an 18px label
   that belongs to no scale in the client. Replace it with the client's own toast
   language: one compact white card over the content, a tinted round badge and a
   red pill action. The selectors are unscoped on purpose - .reload-notice does
   not exist anywhere else in the client. */
.reload-notice {
  position: fixed !important;
  left: 50% !important;
  right: auto !important;
  bottom: 92px !important;
  width: auto !important;
  max-width: min(560px, calc(100% - 340px)) !important;
  height: 46px !important;
  box-sizing: border-box !important;
  display: flex !important;
  align-items: center !important;
  gap: 16px !important;
  margin: 0 !important;
  padding: 0 8px 0 16px !important;
  border: 1px solid rgba(0, 0, 0, .045) !important;
  border-radius: 10px !important;
  background: #fff !important;
  box-shadow: 0 8px 24px rgba(0, 0, 0, .10), 0 2px 6px rgba(0, 0, 0, .05) !important;
  font-size: 13px !important;
  line-height: 20px !important;
  color: #333 !important;
  transform: translateX(-50%) !important;
  animation: bn-notice-rise .28s cubic-bezier(.22, .61, .36, 1) both !important;
  z-index: 1000 !important;
}
@keyframes bn-notice-rise {
  from { opacity: 0; transform: translateX(-50%) translateY(10px); }
  to   { opacity: 1; transform: translateX(-50%) translateY(0); }
}
.reload-notice > div {
  flex: 0 0 auto !important;
  display: flex !important;
  align-items: center !important;
  line-height: 20px !important;
  color: #333 !important;
  font-size: 13px !important;
  font-weight: 400 !important;
  letter-spacing: .2px !important;
  white-space: nowrap !important;
}
/* tinted badge: the market's text button carries no icon of its own */
.reload-notice > div::before {
  content: '' !important;
  flex: 0 0 auto !important;
  width: 20px !important;
  height: 20px !important;
  margin-right: 10px !important;
  border-radius: 50% !important;
  background: #fdecec url("data:image/svg+xml;charset=utf-8,%3Csvg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 24 24' fill='none' stroke='%23ec4141' stroke-width='2' stroke-linecap='round' stroke-linejoin='round'%3E%3Cpath d='M20 11a8 8 0 1 0-2.3 5.7'/%3E%3Cpath d='M20 4v7h-7'/%3E%3C/svg%3E") center / 12px 12px no-repeat !important;
}
.reload-notice > button {
  flex: 0 0 auto !important;
  margin: 0 !important;
  height: 30px !important;
  min-height: 30px !important;
  padding: 0 14px !important;
  border: 0 !important;
  border-radius: 15px !important;
  background: #ec4141 !important;
  color: #fff !important;
  font-size: 13px !important;
  font-weight: 500 !important;
  line-height: 30px !important;
  display: inline-flex !important;
  align-items: center !important;
  gap: 5px !important;
  box-shadow: 0 1px 3px rgba(236, 65, 65, .28) !important;
  transition: background-color .16s ease, transform .12s ease, box-shadow .16s ease !important;
}
.reload-notice > button:hover {
  background: #f25454 !important;
  transform: none !important;
  box-shadow: 0 2px 6px rgba(236, 65, 65, .32) !important;
}
.reload-notice > button:active { transform: scale(.97) !important; }
.reload-notice > button svg {
  width: 13px !important;
  height: 13px !important;
  margin: 0 !important;
  fill: currentColor !important;
}

/* ---- market loading / error ---------------------------------------------
   Both states used to sit 20px below the tab row: a 36px black spinner, 16px
   text and flat buttons. Centre them in the page and use the client's type
   scale (13px secondary, 15px title) with red only on the icon. */
.better-ncm-manager .plugin-market-container.loading {
  display: flex !important;
  flex-direction: column !important;
  flex-wrap: nowrap !important;
  align-items: center !important;
  justify-content: center !important;
  min-height: calc(100vh - 250px) !important;
  padding: 0 !important;
  text-align: center !important;
  animation: bn-market-fade .18s ease both !important;
}
@keyframes bn-market-fade { from { opacity: 0; } to { opacity: 1; } }
.better-ncm-manager .plugin-market-container.loading > svg {
  width: 26px !important;
  height: 26px !important;
  margin: 0 0 16px !important;
  fill: #ec4141 !important;
  opacity: .92 !important;
}
.better-ncm-manager .plugin-market-container.loading > div:not(.loading-actions):not(.error-actions) {
  margin: 0 !important;
  font-size: 13px !important;
  line-height: 20px !important;
  color: #999 !important;
  letter-spacing: .2px !important;
}
.better-ncm-manager .plugin-market-container.loading.error > div:nth-child(2) {
  margin-bottom: 6px !important;
  font-size: 15px !important;
  font-weight: 600 !important;
  color: #333 !important;
}
.better-ncm-manager .plugin-market-container.loading .loading-actions,
.better-ncm-manager .plugin-market-container.loading .error-actions {
  margin-top: 20px !important;
  display: flex !important;
  flex-direction: row !important;
  gap: 10px !important;
  font-size: 13px !important;
}
.better-ncm-manager .plugin-market-container.loading .loading-actions > button,
.better-ncm-manager .plugin-market-container.loading .error-actions > button {
  height: 30px !important;
  padding: 0 18px !important;
  border: 0 !important;
  border-radius: 15px !important;
  background: #f2f2f2 !important;
  color: #333 !important;
  font-size: 13px !important;
  line-height: 30px !important;
  cursor: pointer !important;
  transition: background-color .16s ease !important;
}
.better-ncm-manager .plugin-market-container.loading .loading-actions > button:hover,
.better-ncm-manager .plugin-market-container.loading .error-actions > button:hover {
  background: #e9e9e9 !important;
}
.better-ncm-manager .plugin-market-container.loading.error .error-actions > button:first-child {
  background: #ec4141 !important;
  color: #fff !important;
  box-shadow: 0 1px 3px rgba(236, 65, 65, .28) !important;
}
.better-ncm-manager .plugin-market-container.loading.error .error-actions > button:first-child:hover {
  background: #f25454 !important;
}
`;

  function installMarketTheme() {
    try {
      if (document.getElementById('bn-compat-market-theme')) {
        return;
      }
      var host = document.head || document.documentElement;
      if (!host) { return; }
      var style = document.createElement('style');
      style.id = 'bn-compat-market-theme';
      style.textContent = MARKET_CSS;
      host.appendChild(style);
    } catch (e) { /* cosmetic only */ }
  }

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
    // Only the manager renders assets from the dead host (the market's covers and
    // plugin icons). Walking the whole client page for them on every mutation was
    // pure overhead, so bail out while the manager is not on the page.
    var root = document.querySelector('.better-ncm-manager');
    if (!root) {
      return;
    }
    var nodes = root.querySelectorAll('[style*="url("]');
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
    var images = root.querySelectorAll('img');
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
  // Set by adoptButton() when the entry node had to be re-inserted; only that
  // needs a geometry read afterwards.
  var adoptChanged = false;

  function adoptButton() {
    adoptChanged = false;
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
    if (entry.parentElement !== group) {
      var ops0 = document.querySelector('[class*="WindowOpBar"]');
      if (ops0 && (typeof window.__bnRowAnchor !== 'number' ||
          !isFinite(window.__bnRowAnchor))) {
        // Remember the row width before the entry is appended (diagnostics).
        window.__bnRowAnchor = ops0.getBoundingClientRect().right;
      }
      group.appendChild(entry);
      adoptChanged = true;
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

  // The market renders a "被 xxx 依赖" strip as a sibling of every card. A strip
  // under the card is noise, so the text becomes a small question mark after the
  // title, and hovering only that mark shows the text as a tooltip (the theme's
  // .bncm-dep-badge rules). The badge is a real element so it can be the hover
  // target on its own; it is inserted as a *sibling* of the title, never inside
  // it, because the title's text node belongs to React.
  function decorateCompatibility() {
    try {
      var infos = document.querySelectorAll('.plugin-item-compatibility-info');
      for (var i = 0; i < infos.length; i++) {
        var info = infos[i];
        var card = info.previousElementSibling;
        if (!card || String(card.className || '').indexOf('plugin-item') < 0) {
          continue;
        }
        var title = card.querySelector('.plugin-item-title');
        if (!title || !title.parentNode) {
          continue;
        }
        var tip = String(info.textContent || '').replace(/\s+/g, ' ').trim();
        if (!tip) {
          continue;
        }
        var existing = card.querySelector('.bncm-dep-badge');
        if (existing) {
          if (existing.getAttribute('data-tip') !== tip) {
            existing.setAttribute('data-tip', tip);
          }
          continue;
        }
        var badge = document.createElement('span');
        badge.className = 'bncm-dep-badge';
        badge.setAttribute('data-tip', tip);
        badge.setAttribute('aria-label', tip);
        badge.textContent = '?';
        title.parentNode.insertBefore(badge, title.nextSibling);
      }
    } catch (e) { /* cosmetic only */ }
  }
  // The manager header is drawn by the packed framework, which still calls itself
  // "BetterNCM 1.3.4". This fork ships as NextNCM, so the title is rewritten in
  // place; React restores its own text on every render, and pinButton() (running
  // on the keeper interval) re-applies this.
  var BRAND_NAME = 'NextNCM';
  var BRAND_VERSION = '2.0';

  function brandManager() {
    try {
      var heads = document.querySelectorAll('.bncm-mgr-header h1');
      for (var i = 0; i < heads.length; i++) {
        var h1 = heads[i];
        for (var j = 0; j < h1.childNodes.length; j++) {
          var node = h1.childNodes[j];
          if (node.nodeType === 3) {
            if (node.nodeValue && node.nodeValue.indexOf('BetterNCM') >= 0) {
              node.nodeValue = node.nodeValue.replace(/BetterNCM/g, BRAND_NAME);
            }
          } else if (node.nodeType === 1 &&
                     /^\s*v?\d+\.\d+/.test(node.textContent || '') &&
                     node.textContent !== BRAND_VERSION) {
            node.textContent = BRAND_VERSION;
          }
        }
      }
    } catch (e) { /* cosmetic only */ }
  }

  // The market mounts with no category selected -- the plugin only stores one once
  // a tab is clicked -- so the tab row would show no active indicator at all.
  // Select the first tab once per page load, and only when nothing is selected, so
  // a category the user picked is never overridden.
  var categoryNudged = false;
  var categoryCheckedAt = 0;

  function ensureCategorySelected() {
    try {
      if (categoryNudged) { return; }
      var now = Date.now();
      if (now - categoryCheckedAt < 2000) { return; }
      categoryCheckedAt = now;
      var tabs = document.querySelectorAll('.plugin-market-filter-category button');
      if (!tabs.length) { return; }
      for (var i = 0; i < tabs.length; i++) {
        if (tabs[i].classList.contains('active')) {
          categoryNudged = true;
          return;
        }
      }
      categoryNudged = true;
      if (tabs[0]) { tabs[0].click(); }
    } catch (e) { /* cosmetic only */ }
  }

  function pinButton() {
    brandManager();
    ensureCategorySelected();
    decorateCompatibility();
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
    var lastMediaAt = 0;
    function schedulePin(records) {
      // A menu opening or a page switch produces hundreds of records in one go.
      // Running layout work in the middle of that is what made the window stop
      // responding; the 600 ms keeper picks the state up afterwards anyway.
      if (records && records.length > 150) {
        return;
      }
      if (scheduled) {
        return;
      }
      scheduled = true;
      setTimeout(function () {
        scheduled = false;
        var adopted = adoptButton();
        if (adopted && adoptChanged) {
          positionButton(adopted);
        }
        var now = Date.now();
        if (now - lastMediaAt >= 800) {
          lastMediaAt = now;
          fixMedia();
        }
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
    installMarketTheme();
  } catch (e) { /* keep going */ }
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
