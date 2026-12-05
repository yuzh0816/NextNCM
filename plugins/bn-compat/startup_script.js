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
(function () {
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

  (function installMirrorRewrite() {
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
        return original.call(window, url.replace(DEAD_SOURCES[0], MIRRORS[1])
          .replace(DEAD_SOURCES[1], MIRRORS[1])
          .replace(DEAD_SOURCES[2], MIRRORS[1])
          .replace(DEAD_SOURCES[3], MIRRORS[1]), init);
      });
    };
    mirrored.__bnCompatMirrored = true;
    window.fetch = mirrored;
  })();

  if (window.betterncm_native) {
    return;
  }

  var api = typeof BETTERNCM_API_PATH === 'string' ? BETTERNCM_API_PATH : null;
  var key = typeof BETTERNCM_API_KEY === 'string' ? BETTERNCM_API_KEY : '';
  if (!api) {
    return;
  }

  function get(path, query) {
    try {
      var xhr = new XMLHttpRequest();
      xhr.open('GET', api + path + (query ? '?' + query : ''), false);
      xhr.setRequestHeader('BETTERNCM_API_KEY', key);
      xhr.send(null);
      if (xhr.status !== 200) {
        return null;
      }
      return xhr.responseText;
    } catch (e) {
      return null;
    }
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
      var text = get('/app/datapath');
      datapath = text ? text.replace(/\//g, '\\') : '';
    }
    return datapath;
  }

  var native = {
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
          // Reloading is the closest user-visible equivalent of the native
          // restart; the plugins are reloaded by the framework itself.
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
        var text = get('/fs/exists', encode(apiPath(path)));
        return text === 'true';
      },
      readDir: function (path) {
        var text = get('/fs/read_dir', encode(apiPath(path)));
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
        var text = get('/fs/read_file_text', encode(apiPath(path)));
        return text === null ? '' : text;
      },
      getProperties: function (path) {
        // The market only uses this for a size/date display.
        var text = get('/fs/exists', encode(apiPath(path)));
        return {
          size: 0,
          creationTime: 0,
          lastAccessTime: 0,
          lastWriteTime: 0,
          exists: text === 'true'
        };
      },
      watchDirectory: function () {
        // Development-only feature (hot reload); nothing to watch here.
        return 0;
      }
    }
  };

  window.betterncm_native = native;

  // The 3.x DOM leaves the injected entry inside the settings badge wrapper,
  // which pushes it onto a second row: the icon row is a wrapping flex row that
  // is already exactly filled by three 20px badges, so any extra child (even an
  // absolutely positioned one, while the wrapper still participates in the
  // layout) makes the window buttons wrap. Reparent the entry to <body>, float
  // it with position:fixed and pin it into the free gap between the last badge
  // (skin/theme) and the window-button group: same visual row, zero layout
  // impact on the client's own header.
  function relocate() {
    var button = document.querySelector('[title="BetterNCM"]');
    if (!button) {
      return false;
    }
    var bar = document.querySelector('[class^="IconBar_"]');
    var ops = bar && bar.querySelector('[class*="WindowOpBar"]');
    if (!ops) {
      return false;
    }
    if (button.parentElement !== document.body) {
      document.body.appendChild(button);
    }
    var opsRect = ops.getBoundingClientRect();
    if (opsRect.width === 0 || opsRect.left <= 0) {
      return false;
    }
    var size = 18;
    var style = button.style;
    style.position = 'fixed';
    style.left = (opsRect.left - size - 1) + 'px';
    style.top = (opsRect.top + (opsRect.height - size) / 2) + 'px';
    style.width = size + 'px';
    style.height = size + 'px';
    style.margin = '0';
    style.padding = '0';
    style.display = 'flex';
    style.alignItems = 'center';
    style.justifyContent = 'center';
    style.cursor = 'pointer';
    style.zIndex = '2147483000';
    var svg = button.querySelector('svg');
    if (svg) {
      svg.style.width = size + 'px';
      svg.style.height = size + 'px';
    }
    if (button.dataset.bnCompatBound !== '1') {
      button.dataset.bnCompatBound = '1';
      // Fallback only: snapshot the state during the capture phase, then let the
      // framework's own listener run first (it was registered earlier) and only
      // act when the state did not change, i.e. that listener is missing.
      var openBefore = null;
      button.addEventListener('click', function () {
        var manager = document.querySelector('.better-ncm-manager');
        openBefore = manager ? manager.classList.contains('ncmm-show') : null;
      }, true);
      button.addEventListener('click', function () {
        var manager = document.querySelector('.better-ncm-manager');
        if (!manager || openBefore === null) {
          return;
        }
        var open = manager.classList.contains('ncmm-show');
        if (open !== openBefore) {
          return; // the framework handled it
        }
        var main = document.querySelector('.right-container, section.g-mn');
        if (open) {
          manager.classList.remove('ncmm-show');
          if (main) {
            main.style.display = '';
          }
        } else {
          manager.classList.add('ncmm-show');
          if (main) {
            main.style.display = 'none';
          }
        }
      });
    }
    return true;
  }

  // Keep re-applying for a while: the client re-renders the header on window
  // resize / mode switches and drops the inline positioning with it.
  var attempts = 0;
  var timer = setInterval(function () {
    attempts++;
    relocate(false);
    if (attempts > 240) {
      clearInterval(timer);
    }
  }, 500);
  window.addEventListener('resize', function () {
    relocate();
  });
  relocate(false);
})();
