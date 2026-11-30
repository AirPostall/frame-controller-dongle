// Frame Dongle keybind editor. Served by the dongle itself over its Wi-Fi
// hotspot, so it must not load anything from the internet.
'use strict';
(function () {
  // ---------------------------------------------------------------- helpers
  function $(sel, root) { return (root || document).querySelector(sel); }
  function $$(sel, root) { return Array.prototype.slice.call((root || document).querySelectorAll(sel)); }

  // h('div', {class: 'x', text: 'hi', onclick: fn}, child, [children], 'text')
  function h(tag, attrs) {
    var el = document.createElement(tag);
    if (attrs) {
      Object.keys(attrs).forEach(function (k) {
        var v = attrs[k];
        if (v === null || v === undefined || v === false) return;
        if (k === 'class') el.className = v;
        else if (k === 'text') el.textContent = v;
        else if (k.indexOf('on') === 0) el.addEventListener(k.slice(2), v);
        else el.setAttribute(k, v === true ? '' : String(v));
      });
    }
    for (var i = 2; i < arguments.length; i++) add(el, arguments[i]);
    return el;
  }
  function add(el, kid) {
    if (kid === null || kid === undefined || kid === false) return;
    if (Array.isArray(kid)) { kid.forEach(function (k) { add(el, k); }); return; }
    el.appendChild(typeof kid === 'string' ? document.createTextNode(kid) : kid);
  }

  function request(method, path, body) {
    var opts = { method: method, cache: 'no-store' };
    if (body !== undefined) { opts.body = body; opts.headers = { 'Content-Type': 'text/plain' }; }
    return fetch(path, opts).then(function (r) {
      return r.text().then(function (t) {
        if (!r.ok) throw new Error(t || (r.status + ' ' + r.statusText));
        return t;
      });
    });
  }
  function getText(path) { return request('GET', path); }
  function getJSON(path) { return request('GET', path).then(JSON.parse); }
  function post(path, body) { return request('POST', path, body === undefined ? '' : body); }

  var toastTimer = 0;
  function toast(msg, bad) {
    var t = $('#toast');
    t.textContent = msg;
    t.className = 'toast' + (bad ? ' bad' : '');
    t.hidden = false;
    clearTimeout(toastTimer);
    toastTimer = setTimeout(function () { t.hidden = true; }, bad ? 6000 : 2000);
  }
  function fail(e) { toast(e && e.message ? e.message : String(e), true); }

  // Small in-page dialog (prompt/confirm are unreliable in captive-portal browsers).
  function ask(text, withInput, initial) {
    return new Promise(function (resolve) {
      var m = $('#modal'), form = $('#modal-form'), inp = $('#modal-input');
      $('#modal-text').textContent = text;
      inp.hidden = !withInput;
      inp.value = initial || '';
      m.hidden = false;
      if (withInput) setTimeout(function () { inp.focus(); inp.select(); }, 30);
      function done(v) {
        m.hidden = true;
        form.onsubmit = null;
        $('#modal-cancel').onclick = null;
        resolve(v);
      }
      form.onsubmit = function (e) { e.preventDefault(); done(withInput ? inp.value.trim() : true); };
      $('#modal-cancel').onclick = function () { done(null); };
    });
  }

  function store(key, value) {
    try {
      if (value === undefined) return localStorage.getItem(key);
      localStorage.setItem(key, value);
    } catch (e) { /* private mode or blocked storage */ }
    return null;
  }

  // ----------------------------------------------------------------- labels
  var INPUT_LABEL = {
    a: 'A', b: 'B', x: 'X', y: 'Y',
    dpad_up: 'D-pad up', dpad_down: 'D-pad down', dpad_left: 'D-pad left', dpad_right: 'D-pad right',
    l_bumper: 'Left bumper', r_bumper: 'Right bumper',
    l_trigger_click: 'Left trigger click', r_trigger_click: 'Right trigger click',
    l_grip_click: 'Left grip click', r_grip_click: 'Right grip click',
    l_stick_click: 'Left stick click', r_stick_click: 'Right stick click',
    view: 'View', menu: 'Menu', l_steam: 'Left Steam', r_steam: 'Right Steam',
    extra_1: 'Extra 1', extra_2: 'Extra 2', extra_3: 'Extra 3', extra_4: 'Extra 4'
  };
  var PAD_LABEL = {
    a: 'A', b: 'B', x: 'X', y: 'Y', lb: 'LB', rb: 'RB',
    back: 'Back / View', start: 'Start / Menu', home: 'Home / Guide',
    ls: 'Left stick click', rs: 'Right stick click',
    dpad_up: 'D-pad up', dpad_down: 'D-pad down', dpad_left: 'D-pad left', dpad_right: 'D-pad right',
    lt_button: 'LT click (digital)', rt_button: 'RT click (digital)',
    lt: 'LT fully pulled', rt: 'RT fully pulled',
    lstick_up: 'Left stick up', lstick_down: 'Left stick down',
    lstick_left: 'Left stick left', lstick_right: 'Left stick right',
    rstick_up: 'Right stick up', rstick_down: 'Right stick down',
    rstick_left: 'Right stick left', rstick_right: 'Right stick right'
  };
  // In the DualSense Edge modes the host sees PlayStation buttons.
  var DS_PAD_LABEL = {
    a: 'Cross (A)', b: 'Circle (B)', x: 'Square (X)', y: 'Triangle (Y)', lb: 'L1', rb: 'R1',
    back: 'Create', start: 'Options', home: 'PS button', ls: 'L3 (left stick click)', rs: 'R3 (right stick click)',
    lt_button: 'L2 click (digital)', rt_button: 'R2 click (digital)', lt: 'L2 fully pulled', rt: 'R2 fully pulled',
    extra_1: 'Left back paddle', extra_2: 'Right back paddle', extra_3: 'Left Fn', extra_4: 'Right Fn',
    extra_5: 'Touchpad click', extra_6: 'Mute button'
  };
  var ACTION_LABEL = {
    shift: 'Shift layer while held',
    gyro_off: 'Gyro off while held',
    profile_next: 'Next profile',
    profile_prev: 'Previous profile',
    hotspot: 'Wi-Fi hotspot on/off'
  };
  var KEY_LABEL = {
    esc: 'Esc', lctrl: 'Left Ctrl', lshift: 'Left Shift', lalt: 'Left Alt', lgui: 'Left Win/Cmd',
    rctrl: 'Right Ctrl', rshift: 'Right Shift', ralt: 'Right Alt', rgui: 'Right Win/Cmd',
    lbracket: '[', rbracket: ']', backslash: '\\', semicolon: ';', quote: "'", grave: '`',
    comma: ',', period: '.', slash: '/', minus: '-', equal: '=',
    up: 'Arrow up', down: 'Arrow down', left: 'Arrow left', right: 'Arrow right',
    pageup: 'Page Up', pagedown: 'Page Down', capslock: 'Caps Lock',
    printscreen: 'Print Screen', scrolllock: 'Scroll Lock'
  };
  var OUTPUT_LABEL = { usb_hid: 'USB gamepad', usb_xinput: 'Xbox 360 (USB)', ble_hid: 'Bluetooth gamepad',
    usb_dualsense: 'DualSense Edge (USB)', ble_dualsense: 'DualSense Edge (Bluetooth)' };
  var NO_KEYBOARD = { usb_xinput: 1, usb_dualsense: 1, ble_dualsense: 1 };
  var GROUPS = ['Gamepad buttons', 'Stick and trigger directions', 'Keyboard', 'Dongle actions'];

  function cap(s) { return s.charAt(0).toUpperCase() + s.slice(1); }
  function inputLabel(n) { return INPUT_LABEL[n] || n; }
  function outputMode() { return S.status ? S.status.output.mode : ''; }
  function dsMode() { return /dualsense/.test(outputMode()); }
  function targetLabel(t) {
    if (!t || t === 'none') return 'Nothing';
    var dot = t.indexOf('.'), kind = t.slice(0, dot), n = t.slice(dot + 1);
    if (kind === 'pad' && dsMode() && DS_PAD_LABEL[n]) return DS_PAD_LABEL[n];
    if (kind === 'pad') return PAD_LABEL[n] || (n.indexOf('extra_') === 0 ? 'Extra button ' + n.slice(6) : n);
    if (kind === 'key') return 'Key ' + (KEY_LABEL[n] || (n.length === 1 ? n.toUpperCase() : cap(n)));
    if (kind === 'action') return ACTION_LABEL[n] || n;
    return t;
  }
  function targetGroup(t) {
    if (t.indexOf('key.') === 0) return 2;
    if (t.indexOf('action.') === 0) return 3;
    var n = t.slice(4);
    return (n === 'lt' || n === 'rt' || n.indexOf('stick_') > 0) ? 1 : 0;
  }
  function describe(targets) {
    return targets.length ? targets.map(targetLabel).join(' + ') : 'nothing';
  }

  // ------------------------------------------------------------------ state
  var S = {
    names: null,         // /api/names
    status: null,        // /api/status
    settings: null,      // /api/settings as an object
    profile: null,       // parsed active profile
    version: -1,         // profile version the page last loaded
    lastEdit: 0,         // time of our last edit (ms)
    layer: 'base',
    tab: 'buttons',
    prevButtons: 0,
    detect: false
  };
  var selectTemplate = null;

  // ------------------------------------------------------- profile parsing
  function emptyLayer() { return { bind: {}, stick: {}, trig: {} }; }

  function parseOpts(tokens) {
    var o = {};
    tokens.forEach(function (kv) {
      var i = kv.indexOf('=');
      if (i > 0) o[kv.slice(0, i)] = kv.slice(i + 1);
    });
    return o;
  }

  function parseProfile(text) {
    var p = { name: '', base: emptyLayer(), shift: emptyLayer(), shiftInput: null, gyro: {} };
    text.split('\n').forEach(function (raw) {
      var line = raw.trim();
      if (/^name\s/.test(line)) { p.name = line.slice(5).trim(); return; }
      line = line.replace(/(^|\s)#.*$/, '').trim();
      if (!line) return;
      var tok = line.split(/\s+/), layer = p.base;
      if (tok[0] === 'shift') { layer = p.shift; tok = tok.slice(1); }
      if (tok[0] === 'bind' && tok.length >= 3) {
        if (tok[2] === 'inherit') delete layer.bind[tok[1]];
        else layer.bind[tok[1]] = tok.slice(2).filter(function (t) { return t !== 'none'; });
      } else if (tok[0] === 'stick' && tok.length >= 2) {
        if (tok[2] === 'inherit') delete layer.stick[tok[1]];
        else layer.stick[tok[1]] = parseOpts(tok.slice(2));
      } else if (tok[0] === 'trigger' && tok.length >= 2) {
        if (tok[2] === 'inherit') delete layer.trig[tok[1]];
        else layer.trig[tok[1]] = parseOpts(tok.slice(2));
      } else if (tok[0] === 'gyro' && layer === p.base) {
        var g = tok.slice(1);
        if (g.length && g[0].indexOf('=') < 0) g[0] = 'source=' + g[0];
        p.gyro = parseOpts(g);
      }
    });
    findShift(p);
    return p;
  }

  function findShift(p) {
    p.shiftInput = null;
    Object.keys(p.base.bind).forEach(function (k) {
      if (p.base.bind[k][0] === 'action.shift' && p.shiftInput === null) p.shiftInput = k;
    });
  }

  // ------------------------------------------------------------- data I/O
  function loadProfile() {
    return getText('/api/profile').then(function (text) {
      S.profile = parseProfile(text);
      if (S.tab === 'text') $('#ptext').value = text;
      renderAll();
    });
  }

  function loadStatus() {
    return getJSON('/api/status').then(function (st) {
      var prev = S.status;
      S.status = st;
      renderStatus();
      var changed = !prev || prev.profiles.active !== st.profiles.active;
      var external = S.version >= 0 && st.profiles.version !== S.version && Date.now() - S.lastEdit > 2500;
      S.version = st.profiles.version;
      if (S.profile && (changed || external)) return loadProfile();
    });
  }

  function loadSettings() {
    return getText('/api/settings').then(function (text) {
      var o = {};
      text.split('\n').forEach(function (l) {
        var i = l.indexOf('=');
        if (i > 0) o[l.slice(0, i)] = l.slice(i + 1);
      });
      S.settings = o;
      fillSettings();
    });
  }

  // Sends one profile command to the active profile.
  function sendLine(line) {
    S.lastEdit = Date.now();
    return post('/api/line', line).then(function () {
      S.lastEdit = Date.now();
      return true;
    }).catch(function (e) {
      fail(e);
      return loadProfile().then(function () { return false; });
    });
  }

  function layerPrefix() { return S.layer === 'shift' ? 'shift ' : ''; }

  // --------------------------------------------------------------- buttons
  function buildSelectTemplate() {
    var sel = h('select');
    sel.appendChild(h('option', { value: 'none', text: targetLabel('none') }));
    var kbdOff = S.status && !S.status.keyboard;
    var kbdNote = NO_KEYBOARD[outputMode()] ? ' (not in this output mode)' : ' (turn on keyboard in Device)';
    var groups = GROUPS.map(function (g, i) {
      return h('optgroup', { label: i === 2 && kbdOff ? g + kbdNote : g });
    });
    S.names.targets.forEach(function (t) {
      groups[targetGroup(t)].appendChild(h('option', { value: t, text: targetLabel(t) }));
    });
    groups.forEach(function (g) { sel.appendChild(g); });
    selectTemplate = sel;
  }

  function targetSelect(value, onchange) {
    var s = selectTemplate.cloneNode(true);
    s.value = value;
    if (s.value !== value) {   // a target this page does not know: keep it visible
      s.appendChild(h('option', { value: value, text: value }));
      s.value = value;
    }
    s.addEventListener('change', onchange);
    return s;
  }

  function bindRow(input, index) {
    var row = h('div', { class: 'row', 'data-input': input, 'data-i': index },
      h('div', { class: 'in' },
        h('span', { class: 'dot' }),
        h('span', { class: 'name', text: inputLabel(input) }),
        h('code', { text: input })),
      bindEditor(input));
    return row;
  }

  function refreshRow(input) {
    var row = $('.row[data-input="' + input + '"]');
    if (row) row.replaceChild(bindEditor(input), row.lastChild);
  }

  function bindEditor(input) {
    var P = S.profile, box = h('div', { class: 'targets' });
    var base = P.base.bind[input] || [];
    if (S.layer === 'shift') {
      if (input === P.shiftInput) {
        box.appendChild(h('span', { class: 'same', text: 'This is the shift button' }));
        return box;
      }
      var ov = P.shift.bind[input];
      if (!ov) {
        box.appendChild(h('span', { class: 'same', text: 'Same as normal: ' + describe(base) }));
        box.appendChild(h('button', {
          type: 'button', class: 'small', text: 'Change',
          onclick: function () { commitBind(input, base.length ? base.slice() : []); }
        }));
        return box;
      }
      editTargets(box, input, ov);
      box.appendChild(h('button', {
        type: 'button', class: 'small ghost', text: 'Use normal', title: 'Same as the normal layer',
        onclick: function () {
          sendLine('shift bind ' + input + ' inherit').then(function (ok) {
            if (!ok) return;
            delete P.shift.bind[input];
            refreshRow(input);
          });
        }
      }));
      return box;
    }
    editTargets(box, input, base);
    return box;
  }

  function editTargets(box, input, targets) {
    var list = targets.length ? targets.slice() : ['none'];
    var isShift = list[0] === 'action.shift' && S.layer === 'base';
    var max = isShift ? 2 : 3;
    if (isShift && list.length < 2) list.push('none');
    function commit() {
      var vals = $$('select', box).map(function (s) { return s.value; })
        .filter(function (v) { return v !== 'none'; });
      commitBind(input, vals);
    }
    list.slice(0, max).forEach(function (t, k) {
      if (isShift && k === 1) box.appendChild(h('span', { class: 'tag', text: 'tap sends' }));
      box.appendChild(targetSelect(t, commit));
    });
    if (!isShift && list.length < max && list[0] !== 'none') {
      var plus = h('button', {
        type: 'button', class: 'small ghost', text: '+', title: 'Send something else at the same time',
        onclick: function () {
          var s = targetSelect('none', commit);
          box.insertBefore(s, plus);
          plus.remove();
          s.focus();
        }
      });
      box.appendChild(plus);
    }
  }

  function commitBind(input, targets) {
    var shift = S.layer === 'shift';
    var line = layerPrefix() + 'bind ' + input + ' ' + (targets.length ? targets.join(' ') : 'none');
    return sendLine(line).then(function (ok) {
      if (!ok) return;
      var P = S.profile, L = shift ? P.shift : P.base;
      if (!shift && !targets.length) delete L.bind[input];
      else L.bind[input] = targets;
      var before = P.shiftInput;
      findShift(P);
      if (before !== P.shiftInput) renderAll();
      else refreshRow(input);
    });
  }

  function renderBinds() {
    var list = $('#bind-list');
    list.textContent = '';
    S.names.inputs.forEach(function (name, i) { list.appendChild(bindRow(name, i)); });
  }

  function renderLayerHint() {
    var P = S.profile, hint;
    if (S.layer === 'base') {
      hint = 'What each control does normally.';
    } else if (P.shiftInput) {
      hint = 'While you hold ' + inputLabel(P.shiftInput) + ', these replace the normal bindings. ' +
        'A quick tap of ' + inputLabel(P.shiftInput) + ' sends its tap target instead.';
    } else {
      hint = 'No control is set to "Shift layer while held", so this layer is never used. Set one in Normal.';
    }
    $('#layer-hint').textContent = hint;
    $$('.seg button').forEach(function (b) { b.classList.toggle('on', b.getAttribute('data-layer') === S.layer); });
  }

  // ------------------------------------------------- sticks and triggers
  var STICKS = [['left', 'Left stick', 0], ['right', 'Right stick', 2]];
  var TRIGS = [['l_trigger', 'Left trigger', 4], ['r_trigger', 'Right trigger', 5],
    ['l_grip', 'Left grip', 6], ['r_grip', 'Right grip', 7]];
  var STICK_DEFAULT = { to: 'none', deadzone: '6', outer: '98', anti: '0', curve: '1.0',
    invert_x: '0', invert_y: '0', dpad_threshold: '50' };
  var TRIG_DEFAULT = { to: 'none', deadzone: '2', curve: '1.0', threshold: '0', press: 'none' };

  function withDefaults(o, d) {
    var r = {};
    Object.keys(d).forEach(function (k) { r[k] = o && o[k] !== undefined ? o[k] : d[k]; });
    return r;
  }

  function rangeField(label, key, value, min, max, step, onchange, suffix) {
    var out = h('output', { text: value + (suffix || '') });
    var inp = h('input', { type: 'range', min: min, max: max, step: step || 1, value: value, 'data-key': key });
    inp.addEventListener('input', function () { out.textContent = inp.value + (suffix || ''); });
    inp.addEventListener('change', onchange);
    return h('label', { class: 'field' }, h('span', { text: label }), inp, out);
  }

  function selectField(label, key, value, options, onchange) {
    var s = h('select', { 'data-key': key });
    options.forEach(function (o) { s.appendChild(h('option', { value: o[0], text: o[1] })); });
    s.value = value;
    s.addEventListener('change', onchange);
    return h('label', {}, label, s);
  }

  function checkField(label, key, value, onchange) {
    var c = h('input', { type: 'checkbox', 'data-key': key });
    c.checked = value === '1';
    c.addEventListener('change', onchange);
    return h('label', {}, c, label);
  }

  function readFields(card) {
    var o = {};
    $$('[data-key]', card).forEach(function (el) {
      var k = el.getAttribute('data-key');
      if (el.type === 'checkbox') o[k] = el.checked ? '1' : '0';
      else if (k === 'curve') o[k] = Number(el.value).toFixed(1);
      else o[k] = el.value;
    });
    return o;
  }

  function inheritCard(title, onchange) {
    return h('div', { class: 'card' },
      h('h2', {}, h('span', { text: title })),
      h('p', { class: 'muted small', text: 'Same as the normal layer.' }),
      h('button', { type: 'button', class: 'small', text: 'Change for the shift layer', onclick: onchange }));
  }

  function useNormalButton(kind, name, layerTable) {
    return h('button', {
      type: 'button', class: 'small ghost', text: 'Use normal',
      onclick: function () {
        sendLine('shift ' + kind + ' ' + name + ' inherit').then(function (ok) {
          if (!ok) return;
          delete layerTable[name];
          renderAnalog();
        });
      }
    });
  }

  function stickCard(def) {
    var name = def[0], title = def[1], P = S.profile, shift = S.layer === 'shift';
    var table = shift ? P.shift.stick : P.base.stick;
    if (shift && !table[name]) {
      var ic = inheritCard(title, function () {
        commitStick(name, withDefaults(P.base.stick[name], STICK_DEFAULT), table);
      });
      ic.setAttribute('data-stick', name);
      return ic;
    }
    var o = withDefaults(table[name], STICK_DEFAULT);
    var card = h('div', { class: 'card', 'data-stick': name });
    function changed() { commitStick(name, readFields(card), table); }
    var head = h('h2', {}, h('span', { text: title }), shift ? useNormalButton('stick', name, table) : null);
    var svg = stickSvg(o);
    add(card, [head,
      h('div', { class: 'viz' }, svg),
      selectField('Acts as', 'to', o.to,
        [['left', 'Left stick'], ['right', 'Right stick'], ['dpad', 'D-pad'], ['none', 'Off']], changed),
      rangeField('Deadzone', 'deadzone', o.deadzone, 0, 50, 1, changed, '%'),
      rangeField('Full output at', 'outer', o.outer, 50, 100, 1, changed, '%'),
      rangeField('Anti-deadzone', 'anti', o.anti, 0, 50, 1, changed, '%'),
      rangeField('Response curve (1 = linear)', 'curve', Number(o.curve).toFixed(1), 0.2, 5, 0.1, changed),
      o.to === 'dpad' ? rangeField('D-pad press at', 'dpad_threshold', o.dpad_threshold, 10, 95, 1, changed, '%') : null,
      h('div', { class: 'checks' },
        checkField('Invert X', 'invert_x', o.invert_x, changed),
        checkField('Invert Y', 'invert_y', o.invert_y, changed))]);
    if (o.to !== 'dpad') {   // keep the value when the field is hidden
      card.appendChild(h('input', { type: 'hidden', 'data-key': 'dpad_threshold', value: o.dpad_threshold }));
    }
    return card;
  }

  function commitStick(name, o, table) {
    var line = layerPrefix() + 'stick ' + name + ' to=' + o.to + ' deadzone=' + o.deadzone + ' outer=' + o.outer +
      ' anti=' + o.anti + ' curve=' + o.curve + ' invert_x=' + o.invert_x + ' invert_y=' + o.invert_y +
      ' dpad_threshold=' + o.dpad_threshold;
    return sendLine(line).then(function (ok) {
      if (!ok) return;
      var prevTo = table[name] ? table[name].to : null;
      table[name] = o;
      if (prevTo !== o.to || S.layer === 'shift') renderAnalog();
      else updateStickSvg($('[data-stick="' + name + '"]'), o);
    });
  }

  var SVGNS = 'http://www.w3.org/2000/svg';
  function svgEl(tag, attrs) {
    var el = document.createElementNS(SVGNS, tag);
    Object.keys(attrs).forEach(function (k) { el.setAttribute(k, attrs[k]); });
    return el;
  }
  function stickSvg(o) {
    var svg = svgEl('svg', { viewBox: '-1.1 -1.1 2.2 2.2', role: 'img', 'aria-label': 'Stick position' });
    svg.appendChild(svgEl('circle', { class: 'ring', cx: 0, cy: 0, r: 1, 'vector-effect': 'non-scaling-stroke' }));
    svg.appendChild(svgEl('circle', { class: 'dz', cx: 0, cy: 0, r: o.deadzone / 100 }));
    svg.appendChild(svgEl('circle', { class: 'outer', cx: 0, cy: 0, r: o.outer / 100, 'vector-effect': 'non-scaling-stroke' }));
    svg.appendChild(svgEl('circle', { class: 'raw', cx: 0, cy: 0, r: 0.07 }));
    svg.appendChild(svgEl('circle', { class: 'out', cx: 0, cy: 0, r: 0.05 }));
    return svg;
  }
  function updateStickSvg(card, o) {
    if (!card) return;
    var dz = $('.dz', card), outer = $('.outer', card);
    if (dz) dz.setAttribute('r', o.deadzone / 100);
    if (outer) outer.setAttribute('r', o.outer / 100);
  }

  function trigCard(def) {
    var name = def[0], title = def[1], P = S.profile, shift = S.layer === 'shift';
    var table = shift ? P.shift.trig : P.base.trig;
    if (shift && !table[name]) {
      var ic = inheritCard(title, function () {
        commitTrig(name, withDefaults(P.base.trig[name], TRIG_DEFAULT), table);
      });
      ic.setAttribute('data-trig', name);
      return ic;
    }
    var o = withDefaults(table[name], TRIG_DEFAULT);
    var press = o.press === 'none' ? [] : o.press.split(',');
    var card = h('div', { class: 'card', 'data-trig': name });
    function changed() {
      var f = readFields(card);
      var p = $$('select.press', card).map(function (s) { return s.value; })
        .filter(function (v) { return v !== 'none'; });
      f.press = p.length ? p.join(',') : 'none';
      commitTrig(name, f, table);
    }
    var p1 = targetSelect(press[0] || 'none', changed);
    var p2 = targetSelect(press[1] || 'none', changed);
    p1.classList.add('press');
    p2.classList.add('press');
    add(card, [
      h('h2', {}, h('span', { text: title }), shift ? useNormalButton('trigger', name, table) : null),
      h('div', { class: 'bar', 'data-bar': name }, h('i', { class: 'r' }), h('i', { class: 'o' }),
        h('b', { style: 'left:' + o.threshold + '%' + (Number(o.threshold) ? '' : ';display:none') })),
      h('div', { class: 'legend' }, h('span', {}, h('i', { style: 'background:var(--muted)' }), 'controller'),
        h('span', {}, h('i', { style: 'background:var(--accent)' }), 'sent'),
        h('span', {}, h('i', { style: 'background:var(--warn)' }), 'click point')),
      selectField('Acts as', 'to', o.to, [['lt', 'LT (left trigger)'], ['rt', 'RT (right trigger)'], ['none', 'Off']], changed),
      rangeField('Deadzone', 'deadzone', o.deadzone, 0, 50, 1, changed, '%'),
      rangeField('Response curve (1 = linear)', 'curve', Number(o.curve).toFixed(1), 0.2, 5, 0.1, changed),
      rangeField('Click point (0 = no click)', 'threshold', o.threshold, 0, 100, 1, changed, '%'),
      h('label', {}, 'At the click point, also send', h('div', { class: 'targets' }, p1, p2))]);
    return card;
  }

  function commitTrig(name, o, table) {
    var line = layerPrefix() + 'trigger ' + name + ' to=' + o.to + ' deadzone=' + o.deadzone + ' curve=' + o.curve +
      ' threshold=' + o.threshold + ' press=' + o.press;
    return sendLine(line).then(function (ok) {
      if (!ok) return;
      var wasInherited = !table[name];
      table[name] = o;
      var bar = $('[data-bar="' + name + '"] b');
      if (wasInherited || !bar) { renderAnalog(); return; }
      bar.style.left = o.threshold + '%';
      bar.style.display = Number(o.threshold) ? '' : 'none';
    });
  }

  // ------------------------------------------------------------------ gyro
  var GYRO_DEFAULT = { source: 'right', scale: '1.00', invert_pitch: '0', invert_yaw: '0', invert_roll: '0' };

  function gyroCard() {
    var o = withDefaults(S.profile.gyro, GYRO_DEFAULT), shift = S.layer === 'shift';
    var card = h('div', { class: 'card', id: 'gyro-card' });
    function changed() {
      var f = readFields(card);
      f.scale = Number(f.scale).toFixed(2);
      commitGyro(f);
    }
    var note = null;
    if (shift) note = 'Gyro settings are the same in both layers.';
    else if (S.status && S.status.output.enabled && !S.status.motion)
      note = 'The host only gets gyro in the DualSense Edge output modes (Device tab).';
    add(card, [
      h('h2', {}, h('span', { text: 'Gyro' })),
      note ? h('p', { class: 'muted small', text: note }) : null,
      selectField('Motion from', 'source', o.source,
        [['right', 'Right controller'], ['left', 'Left controller'], ['off', 'Off']], changed),
      rangeField('Sensitivity (1 = real speed)', 'scale', Number(o.scale).toFixed(1), 0.1, 4, 0.1, changed, '×'),
      h('div', { class: 'checks' },
        checkField('Invert up/down', 'invert_pitch', o.invert_pitch, changed),
        checkField('Invert left/right', 'invert_yaw', o.invert_yaw, changed),
        checkField('Invert roll', 'invert_roll', o.invert_roll, changed)),
      h('p', { class: 'muted small gyro-live' }),
      h('p', { class: 'muted small', text: 'To pause gyro aiming (to re-center, say), set a control to ' +
        '"Gyro off while held" on the Buttons tab.' })]);
    if (shift) $$('select, input', card).forEach(function (el) { el.disabled = true; });
    return card;
  }

  function commitGyro(o) {
    var line = 'gyro source=' + o.source + ' scale=' + o.scale + ' invert_pitch=' + o.invert_pitch +
      ' invert_yaw=' + o.invert_yaw + ' invert_roll=' + o.invert_roll;
    return sendLine(line).then(function (ok) { if (ok) S.profile.gyro = o; });
  }

  // What the host gets, in degrees per second (16 units per deg/s).
  function gyroText(L) {
    var src = withDefaults(S.profile.gyro, GYRO_DEFAULT).source;
    if (src === 'off') return 'Live: gyro is off.';
    var side = src === 'left' ? 0 : 1, name = src === 'left' ? 'left' : 'right';
    if (!((L.motion >> side) & 1)) return 'Live: no motion data from the ' + name + ' controller yet.';
    var raw = L.gyro.slice(side * 3, side * 3 + 3), g = L.pad_gyro;
    var moving = Math.max.apply(null, raw.map(Math.abs)) > 48;   // 3 deg/s
    if (moving && !g[0] && !g[1] && !g[2]) return 'Live: gyro paused ("Gyro off while held" is held).';
    var d = g.map(function (v) { return Math.round(v / 16); });
    return 'Live, sent to the host: up/down ' + d[0] + '°/s · left/right ' + d[1] + '°/s · roll ' + d[2] + '°/s';
  }

  function renderAnalog() {
    var sl = $('#stick-list'), tl = $('#trig-list'), gl = $('#gyro-list');
    sl.textContent = '';
    tl.textContent = '';
    gl.textContent = '';
    STICKS.forEach(function (d) { sl.appendChild(stickCard(d)); });
    TRIGS.forEach(function (d) { tl.appendChild(trigCard(d)); });
    gl.appendChild(gyroCard());
  }

  // ------------------------------------------------------------------ live
  function liveWanted() {
    return $('#live-on').checked && !document.hidden && (S.tab === 'buttons' || S.tab === 'analog') && S.names;
  }

  function liveLoop() {
    if (!liveWanted()) { setTimeout(liveLoop, 400); return; }
    getJSON('/api/live').then(paintLive, function () { /* ignore one missed frame */ })
      .then(function () { setTimeout(liveLoop, 100); });
  }

  function pill(text) { return h('span', { class: 'pill', text: text }); }
  function pct(v) { return Math.round(Math.abs(v) / 327.67); }

  function paintLive(L) {
    var names = S.names;
    // Rows light up while their control is held.
    $$('#bind-list .row').forEach(function (row) {
      var i = Number(row.getAttribute('data-i'));
      row.classList.toggle('pressed', ((L.buttons >>> i) & 1) === 1);
    });
    // Controller side.
    var inp = [];
    names.inputs.forEach(function (n, i) { if ((L.buttons >>> i) & 1) inp.push(pill(inputLabel(n))); });
    if (Math.hypot(L.axes[0], L.axes[1]) > 6000) inp.push(pill('Left stick'));
    if (Math.hypot(L.axes[2], L.axes[3]) > 6000) inp.push(pill('Right stick'));
    ['Left trigger', 'Right trigger', 'Left grip', 'Right grip'].forEach(function (n, k) {
      if (L.axes[4 + k] > 1600) inp.push(pill(n + ' ' + pct(L.axes[4 + k]) + '%'));
    });
    if (!L.connected) inp = [h('span', { class: 'muted small', text: 'no controller connected' })];
    var li = $('#live-in');
    li.textContent = '';
    add(li, inp);
    // Host side.
    var out = [];
    names.pad_buttons.forEach(function (n, i) { if ((L.pad_buttons >>> i) & 1) out.push(pill(targetLabel('pad.' + n))); });
    if (Math.hypot(L.pad_axes[0], L.pad_axes[1]) > 3000) out.push(pill('Left stick'));
    if (Math.hypot(L.pad_axes[2], L.pad_axes[3]) > 3000) out.push(pill('Right stick'));
    if (L.pad_axes[4] > 1600) out.push(pill('LT ' + pct(L.pad_axes[4]) + '%'));
    if (L.pad_axes[5] > 1600) out.push(pill('RT ' + pct(L.pad_axes[5]) + '%'));
    (L.keys || []).forEach(function (k) { out.push(pill(targetLabel(k))); });
    var lo = $('#live-out');
    lo.textContent = '';
    add(lo, out);

    // "Find a button": jump to the next control pressed.
    var rising = (L.buttons & ~S.prevButtons) >>> 0;
    S.prevButtons = L.buttons;
    if (S.detect && rising) {
      var i = 0;
      while (!((rising >>> i) & 1)) i++;
      var row = $('#bind-list .row[data-i="' + i + '"]');
      setDetect(false);
      if (row) {
        row.scrollIntoView({ block: 'center', behavior: 'smooth' });
        row.classList.remove('flash');
        void row.offsetWidth;
        row.classList.add('flash');
      }
    }

    // Sticks and triggers.
    if (S.tab === 'analog') {
      STICKS.forEach(function (d) {
        var card = $('[data-stick="' + d[0] + '"]');
        var raw = card && $('.raw', card), o = card && $('.out', card);
        if (!raw) return;   // shift layer card that follows the normal layer
        raw.setAttribute('cx', L.axes[d[2]] / 32767);
        raw.setAttribute('cy', L.axes[d[2] + 1] / 32767);
        var to = $('select[data-key="to"]', card).value;
        var base = to === 'left' ? 0 : to === 'right' ? 2 : -1;
        o.style.display = base < 0 ? 'none' : '';
        if (base >= 0) {
          o.setAttribute('cx', L.pad_axes[base] / 32767);
          o.setAttribute('cy', L.pad_axes[base + 1] / 32767);
        }
      });
      TRIGS.forEach(function (d) {
        var bar = $('[data-bar="' + d[0] + '"]');
        if (!bar) return;
        var card = bar.parentNode, to = $('select[data-key="to"]', card).value;
        $('i.r', bar).style.width = pct(L.axes[d[2]]) + '%';
        var o = to === 'lt' ? L.pad_axes[4] : to === 'rt' ? L.pad_axes[5] : 0;
        $('i.o', bar).style.width = pct(o) + '%';
      });
      var live = $('#gyro-card .gyro-live');
      if (live && L.pad_gyro) live.textContent = gyroText(L);
    }
  }

  function setDetect(on) {
    S.detect = on;
    var b = $('#detect');
    b.classList.toggle('on', on);
    b.textContent = on ? 'Press a control on the controller…' : 'Find a button';
    if (on && !$('#live-on').checked) { $('#live-on').checked = true; }
  }

  // ---------------------------------------------------------------- status
  function chip(el, text, cls) {
    el.textContent = text;
    el.className = 'chip' + (cls ? ' ' + cls : '');
  }

  function fmtUs(l) {
    if (!l || !l.count) return 'no data yet';
    return 'avg ' + l.avg_us + ' µs · p50 ' + l.p50_us + ' · p99 ' + l.p99_us + ' · max ' + l.max_us;
  }
  function fmtUptime(s) {
    var hrs = Math.floor(s / 3600), m = Math.floor((s % 3600) / 60);
    return (hrs ? hrs + ' h ' : '') + m + ' min';
  }

  function renderStatus() {
    var st = S.status;
    $('#fw').textContent = 'v' + st.fw;
    if (st.link.kind === 'probe') chip($('#chip-link'), 'Probe mode', 'warn');
    else if (st.link.kind === 'test') chip($('#chip-link'), 'Test pattern', 'ok');
    else chip($('#chip-link'), 'Controller: ' + (st.link.connected ? 'connected' : 'not connected'), st.link.connected ? 'ok' : 'warn');
    if (!st.output.enabled) chip($('#chip-out'), 'Output off (probe)', '');
    else chip($('#chip-out'), (OUTPUT_LABEL[st.output.mode] || st.output.mode) + ': ' + (st.output.connected ? 'connected' : 'waiting for host'),
      st.output.connected ? 'ok' : 'warn');

    // Profile list.
    var sel = $('#profile-select');
    var want = st.profiles.slots.map(function (s) { return s.slot + ':' + s.name; }).join('|') + '#' + st.profiles.active;
    if (sel.getAttribute('data-sig') !== want) {
      sel.textContent = '';
      st.profiles.slots.forEach(function (s) {
        sel.appendChild(h('option', { value: s.slot, text: (s.slot + 1) + '. ' + s.name }));
      });
      sel.value = String(st.profiles.active);
      sel.setAttribute('data-sig', want);
    }

    // Device tab.
    var dl = $('#status-list');
    dl.textContent = '';
    function row(k, v) { dl.appendChild(h('dt', { text: k })); dl.appendChild(h('dd', { text: v })); }
    row('Controller link', st.link.kind + ': ' + st.link.status);
    row('Output', (st.output.enabled ? (OUTPUT_LABEL[st.output.mode] || st.output.mode) + ': ' : '') + st.output.status);
    row('Input packets', st.stats.input_hz + ' per second (' + st.stats.inputs + ' total)');
    row('Dongle delay', fmtUs(st.stats.pipeline));
    row('Waiting for host', fmtUs(st.stats.host));
    row('Hotspot', st.hotspot.ssid + ' · ' + st.hotspot.clients + ' connected');
    row('Uptime', fmtUptime(st.uptime_s));
    $('#d-pair').hidden = st.link.kind !== 'ble_gamepad';
  }

  // -------------------------------------------------------------- settings
  function fillSettings() {
    var f = $('#settings'), o = S.settings;
    f.output.value = o.output;
    f.link.value = o.link;
    f.keyboard.checked = o.keyboard === '1';
    f.ap_ssid.value = o.ap_ssid || '';
    f.ap_pass.value = '';
    f.ap_open.checked = o.ap_open === '1';
    f.ap_timeout_min.value = o.ap_timeout_min;
  }

  function saveSettings(e) {
    e.preventDefault();
    var f = $('#settings'), o = S.settings, lines = [];
    function put(k, v) { if (String(v) !== String(o[k])) lines.push(k + '=' + v); }
    put('output', f.output.value);
    put('link', f.link.value);
    put('keyboard', f.keyboard.checked ? '1' : '0');
    put('ap_ssid', f.ap_ssid.value.trim());
    put('ap_timeout_min', f.ap_timeout_min.value || '0');
    var pass = f.ap_pass.value;
    if (f.ap_open.checked && o.ap_open !== '1') {
      lines.push('ap_pass=');
    } else if (!f.ap_open.checked && pass === '' && o.ap_open === '1') {
      toast('Enter a hotspot password (8 to 63 characters) to close the hotspot.', true);
      return;
    } else if (!f.ap_open.checked && pass !== '') {
      if (pass.length < 8) { toast('The hotspot password needs at least 8 characters.', true); return; }
      lines.push('ap_pass=' + pass);
    }
    if (!lines.length) { toast('Nothing changed'); return; }
    post('/api/settings', lines.join('\n')).then(function (t) {
      if (t.indexOf('restarting') >= 0) {
        waitForRestart('Restarting with the new settings…');
      } else {
        toast('Saved. Hotspot changes apply the next time it turns on.');
        loadSettings();
      }
    }).catch(fail);
  }

  function waitForRestart(text) {
    $('#overlay-text').textContent = text + ' If your phone drops the hotspot, join it again; this page reloads by itself.';
    $('#overlay').hidden = false;
    var started = Date.now();
    function tryAgain() {
      fetch('/api/status', { cache: 'no-store' }).then(function (r) {
        if (r.ok && Date.now() - started > 2500) location.reload();
        else setTimeout(tryAgain, 1500);
      }, function () { setTimeout(tryAgain, 1500); });
    }
    setTimeout(tryAgain, 2500);
  }

  // -------------------------------------------------------------- profiles
  function activeSlot() { return S.status.profiles.active; }
  function slotName(slot) {
    var s = S.status.profiles.slots.filter(function (x) { return x.slot === slot; })[0];
    return s ? s.name : 'Profile ' + (slot + 1);
  }
  function afterProfileChange() {
    return loadStatus().then(loadProfile).catch(fail);
  }

  function useProfile() {
    var slot = Number($('#profile-select').value);
    post('/api/profile/use?slot=' + slot).then(afterProfileChange).catch(fail);
  }

  function newProfile() {
    var used = S.status.profiles.slots.map(function (s) { return s.slot; });
    var free = -1;
    for (var i = 0; i < 8; i++) if (used.indexOf(i) < 0) { free = i; break; }
    if (free < 0) { toast('All 8 profile slots are in use. Delete one first.', true); return; }
    ask('Name for the new profile (it starts as a copy of "' + slotName(activeSlot()) + '"):', true, 'Profile ' + (free + 1))
      .then(function (name) {
        if (!name) return;
        return post('/api/profile/copy?from=' + activeSlot() + '&to=' + free)
          .then(function () { return post('/api/profile/rename?slot=' + free, name); })
          .then(function () { return post('/api/profile/use?slot=' + free); })
          .then(afterProfileChange);
      }).catch(fail);
  }

  function renameProfile() {
    var slot = activeSlot();
    ask('New name:', true, slotName(slot)).then(function (name) {
      if (!name) return;
      return post('/api/profile/rename?slot=' + slot, name).then(afterProfileChange);
    }).catch(fail);
  }

  function resetProfile() {
    var slot = activeSlot();
    ask('Reset "' + slotName(slot) + '" to the default bindings?', false).then(function (yes) {
      if (!yes) return;
      return post('/api/profile/reset?slot=' + slot).then(afterProfileChange);
    }).catch(fail);
  }

  function deleteProfile() {
    var slot = activeSlot(), slots = S.status.profiles.slots;
    if (slots.length < 2) { toast('This is the only profile, so it cannot be deleted.', true); return; }
    var other = slots.filter(function (s) { return s.slot !== slot; })[0].slot;
    ask('Delete "' + slotName(slot) + '"? The dongle switches to "' + slotName(other) + '".', false).then(function (yes) {
      if (!yes) return;
      return post('/api/profile/use?slot=' + other)
        .then(function () { return post('/api/profile/delete?slot=' + slot); })
        .then(afterProfileChange);
    }).catch(fail);
  }

  // ------------------------------------------------------------ text tab
  function loadText() {
    $('#ptext-err').hidden = true;
    return getText('/api/profile').then(function (t) { $('#ptext').value = t; }).catch(fail);
  }

  function saveText() {
    var err = $('#ptext-err');
    err.hidden = true;
    S.lastEdit = Date.now();
    request('PUT', '/api/profile?slot=' + activeSlot(), $('#ptext').value).then(function () {
      toast('Saved');
      return loadStatus().then(loadProfile);
    }).catch(function (e) {
      err.textContent = e.message;
      err.hidden = false;
    });
  }

  function downloadText() {
    var name = (S.profile && S.profile.name ? S.profile.name : 'profile').replace(/[^\w.-]+/g, '_');
    var blob = new Blob([$('#ptext').value], { type: 'text/plain' });
    var a = h('a', { href: URL.createObjectURL(blob), download: name + '.txt' });
    document.body.appendChild(a);
    a.click();
    setTimeout(function () { URL.revokeObjectURL(a.href); a.remove(); }, 1000);
  }

  function loadFile(e) {
    var file = e.target.files[0];
    if (!file) return;
    var r = new FileReader();
    r.onload = function () {
      $('#ptext').value = String(r.result);
      toast('Loaded. Press "Save to profile" to use it.');
    };
    r.readAsText(file);
    e.target.value = '';
  }

  // ----------------------------------------------------------------- tabs
  function showTab(tab) {
    S.tab = tab;
    store('tab', tab);
    $$('.tabs button').forEach(function (b) { b.classList.toggle('on', b.getAttribute('data-tab') === tab); });
    $$('.tab').forEach(function (s) { s.hidden = s.id !== 'tab-' + tab; });
    $('#layerbar').hidden = !(tab === 'buttons' || tab === 'analog');
    if (tab === 'text') loadText();
    if (tab === 'device') loadSettings().catch(fail);
  }

  function setLayer(layer) {
    S.layer = layer;
    renderAll();
  }

  function renderAll() {
    if (!S.profile || !S.names) return;
    renderLayerHint();
    renderBinds();
    renderAnalog();
  }

  // ------------------------------------------------------------- startup
  function wire() {
    $$('.tabs button').forEach(function (b) {
      b.addEventListener('click', function () { showTab(b.getAttribute('data-tab')); });
    });
    $$('.seg button').forEach(function (b) {
      b.addEventListener('click', function () { setLayer(b.getAttribute('data-layer')); });
    });
    $('#detect').addEventListener('click', function () { setDetect(!S.detect); });
    $('#profile-select').addEventListener('change', useProfile);
    $('#p-new').addEventListener('click', newProfile);
    $('#p-rename').addEventListener('click', renameProfile);
    $('#p-reset').addEventListener('click', resetProfile);
    $('#p-delete').addEventListener('click', deleteProfile);
    $('#t-save').addEventListener('click', saveText);
    $('#t-reload').addEventListener('click', loadText);
    $('#t-download').addEventListener('click', downloadText);
    $('#t-file').addEventListener('change', loadFile);
    $('#settings').addEventListener('submit', saveSettings);
    $('#d-stats').addEventListener('click', function () {
      post('/api/stats/reset').then(function () { toast('Stats reset'); return loadStatus(); }).catch(fail);
    });
    $('#d-pair').addEventListener('click', function () {
      post('/api/pair').then(function (t) { toast(t); }).catch(fail);
    });
    $('#d-reboot').addEventListener('click', function () {
      ask('Restart the dongle?', false).then(function (yes) {
        if (!yes) return;
        return post('/api/reboot').then(function () { waitForRestart('Restarting…'); });
      }).catch(fail);
    });
    $('#d-hotspot').addEventListener('click', function () {
      ask('Turn the hotspot off? This page disconnects. Press BOOT on the board to turn it back on.', false)
        .then(function (yes) {
          if (!yes) return;
          return post('/api/hotspot/off').then(function () {
            $('#overlay-text').textContent = 'The hotspot is off. Press BOOT on the board (or shift + Menu) to turn it on again.';
            $('#overlay').hidden = false;
          });
        }).catch(fail);
    });
  }

  function statusLoop() {
    setTimeout(function () {
      (document.hidden ? Promise.resolve() : loadStatus()).catch(function () { /* offline for a moment */ })
        .then(statusLoop);
    }, 2000);
  }

  function start() {
    Promise.all([getJSON('/api/names'), getJSON('/api/status')]).then(function (r) {
      S.names = r[0];
      S.status = r[1];
      S.version = r[1].profiles.version;
      renderStatus();
      buildSelectTemplate();
      return loadProfile();
    }).then(function () {
      var tab = store('tab');
      showTab(tab && $('[data-tab="' + tab + '"]') ? tab : 'buttons');
      liveLoop();
      statusLoop();
    }).catch(function (e) {
      fail(e);
      setTimeout(start, 3000);
    });
  }

  wire();
  start();
})();
