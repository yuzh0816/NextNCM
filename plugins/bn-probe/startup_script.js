(function () {
  var lines = [];
  var seen = {};

  function say(s) { lines.push(s); }

  function post(name, text) {
    try {
      fetch(BETTERNCM_API_PATH + '/fs/write_file_text?path=' + encodeURIComponent(name), {
        method: 'POST',
        headers: { 'BETTERNCM_API_KEY': BETTERNCM_API_KEY },
        body: text
      });
    } catch (e) { say('post_failed=' + e); }
  }

  function rect(el) {
    var r = el.getBoundingClientRect();
    return Math.round(r.left) + ',' + Math.round(r.top) + ' ' +
           Math.round(r.width) + 'x' + Math.round(r.height);
  }

  function cls(el) { return (el.className && el.className.toString) ? el.className.toString() : ''; }

  window.addEventListener('error', function (e) {
    say('ERROR ' + e.message + ' @ ' + (e.filename || '') + ':' + e.lineno);
  });
  window.addEventListener('unhandledrejection', function (e) {
    try { say('REJECTION ' + (e.reason && (e.reason.stack || e.reason.message || e.reason))); }
    catch (x) { say('REJECTION unprintable'); }
  });

  function dump(tag) {
    say('=== ' + tag + ' ===');
    var btns = document.querySelectorAll('a[title="BetterNCM"], [title="BetterNCM"]');
    say('bn_titled=' + btns.length);
    var mgrs = document.querySelectorAll('.better-ncm-manager');
    say('manager=' + mgrs.length);
    for (var j = 0; j < mgrs.length; j++) {
      var m = mgrs[j], cs = window.getComputedStyle(m), r = m.getBoundingClientRect();
      say('  mgr cls="' + cls(m) + '" rect=' + rect(m) + ' kids=' + m.childElementCount +
          ' htmlLen=' + m.innerHTML.length + ' display=' + cs.display +
          ' pos=' + cs.position + ' left=' + cs.left + ' z=' + cs.zIndex +
          ' vis=' + cs.visibility + ' opacity=' + cs.opacity);
    }
    // top-right area inventory
    var all = document.querySelectorAll('a, div, span, button, i, svg');
    var rects = [];
    for (var i = 0; i < all.length; i++) {
      var el = all[i];
      var rr = el.getBoundingClientRect();
      if (rr.width > 8 && rr.height > 8 && rr.top < 90 && rr.right > window.innerWidth - 400) {
        rects.push('  ' + el.tagName + ' cls="' + cls(el) + '" title="' + (el.title || '') +
                   '" rect=' + Math.round(rr.left) + ',' + Math.round(rr.top) + ' ' +
                   Math.round(rr.width) + 'x' + Math.round(rr.height) +
                   ' href="' + (el.getAttribute ? (el.getAttribute('href') || '') : '') + '"');
      }
    }
    say('topright_elements=' + rects.length);
    lines = lines.concat(rects.slice(0, 40));

    var setting = document.querySelector('.cmd-icon-setting, a[href="#/m/setting/"], a[href^="#/m/setting"]');
    if (setting) {
      var p = setting.parentElement;
      say('setting_found cls="' + cls(setting) + '" rect=' + rect(setting) + ' href=' +
          (setting.getAttribute('href') || ''));
      say('setting_parent tag=' + p.tagName + ' cls="' + cls(p) + '" kids=' + p.children.length +
          ' rect=' + rect(p) + ' display=' + window.getComputedStyle(p).display +
          ' flexWrap=' + window.getComputedStyle(p).flexWrap);
      for (var k = 0; k < p.children.length; k++) {
        var c = p.children[k];
        say('   kid[' + k + '] ' + c.tagName + ' cls="' + cls(c) + '" title="' + (c.title || '') +
            '" rect=' + rect(c));
      }
    } else {
      say('setting_found=NO');
    }
    say('frames=' + window.frames.length + ' styles=' + document.querySelectorAll('style').length);

    var bn = document.querySelector('[title="BetterNCM"]');
    if (bn) {
      var bp = bn.parentElement, br = bn.getBoundingClientRect(), bcs = window.getComputedStyle(bn);
      say('bn parent=' + bp.tagName + ' cls="' + cls(bp) + '" rect=' + rect(bn) +
          ' pos=' + bcs.position + ' left=' + bcs.left + ' top=' + bcs.top +
          ' display=' + bcs.display + ' vis=' + bcs.visibility + ' z=' + bcs.zIndex);
    }
    var bar = document.querySelector('[class^="IconBar_"]');
    if (bar) {
      var bcs2 = window.getComputedStyle(bar);
      say('bar cls="' + cls(bar) + '" rect=' + rect(bar) + ' display=' + bcs2.display +
          ' flexWrap=' + bcs2.flexWrap + ' overflow=' + bcs2.overflow +
          ' kids=' + bar.children.length);
      for (var b = 0; b < bar.children.length; b++) {
        var bc = bar.children[b];
        say('   bar_kid[' + b + '] ' + bc.tagName + ' cls="' + cls(bc) + '" rect=' + rect(bc) +
            ' pos=' + window.getComputedStyle(bc).position);
      }
    } else {
      say('bar=NO');
    }
    var ops = bar && bar.querySelector('[class*="WindowOpBar"]');
    say('ops=' + (ops ? cls(ops) + ' rect=' + rect(ops) : 'NO'));
  }

  function tick(tag) {
    lines = [];
    dump(tag);
    var text = lines.join('\n');
    if (seen[text]) return;
    seen[text] = 1;
    post('bnprobe.txt', text + '\n');
  }

  var n = 0;
  function loop() {
    if (n === 3) {
      var btn = document.querySelector('[title="BetterNCM"]');
      if (btn) {
        say('--- clicking ---');
        try { btn.click(); say('click_ok'); } catch (e) { say('click_error=' + e); }
      } else {
        say('click_skipped=no_button');
      }
    }
    tick('t+' + n);
    n++;
    if (n < 10) setTimeout(loop, 2000);
  }
  if (document.readyState === 'complete') setTimeout(loop, 1200);
  else window.addEventListener('load', function () { setTimeout(loop, 1200); });
})();
