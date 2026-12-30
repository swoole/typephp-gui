#pragma once

/* Name of the WebView message handler bound by TypePHP desktop apps. */
#define TYPEPHP_IPC_HANDLER "typephp"

/* JSON IPC bridge injected via webview_set_init_script() before page HTML. */
#define TYPEPHP_BRIDGE_JS_IMPL(POST) \
    "(function(){" \
    "  if (window.typephp) return;" \
    "  var seq = 0, pending = {}, listeners = Object.create(null), earlyEvents = Object.create(null);" \
    "  function settle(id, ok, value) {" \
    "    var p = pending[id]; if (!p) return;" \
    "    delete pending[id];" \
    "    if (p.timer) clearTimeout(p.timer);" \
    "    if (ok) p.resolve(value); else p.reject(value);" \
    "  }" \
    "  window.typephp = {" \
    "    invoke: function(cmd, payload, opts) {" \
    "      var id = ++seq, opt = opts || {};" \
    "      return new Promise(function(resolve, reject) {" \
    "        pending[id] = {resolve: resolve, reject: reject, timer: null};" \
    "        if (opt.timeout > 0) {" \
    "          pending[id].timer = setTimeout(function(){" \
    "            settle(id, false, new Error('IPC timeout: ' + cmd));" \
    "          }, opt.timeout);" \
    "        }" \
    "        if (opt.signal) {" \
    "          if (opt.signal.aborted) {" \
    "            settle(id, false, new Error('IPC aborted: ' + cmd)); return;" \
    "          }" \
    "          opt.signal.addEventListener('abort', function(){" \
    "            settle(id, false, new Error('IPC aborted: ' + cmd));" \
    "          }, {once: true});" \
    "        }" \
    "        try { " POST "(" \
    "          JSON.stringify({id: id, cmd: cmd, payload: payload || {}," \
    "                          origin: location.href}));" \
    "        } catch (e) { settle(id, false, e); }" \
    "      });" \
    "    }," \
    "    on: function(event, cb) {" \
    "      var list = (listeners[event] = listeners[event] || []);" \
    "      if (list.indexOf(cb) === -1) list.push(cb);" \
    "      var queued = earlyEvents[event];" \
    "      if (queued) {" \
    "        delete earlyEvents[event];" \
    "        for (var i = 0; i < queued.length; i++) {" \
    "          try { cb(queued[i]); } catch (e) {}" \
    "        }" \
    "      }" \
    "      return function() { window.typephp.off(event, cb); };" \
    "    }," \
    "    off: function(event, cb) {" \
    "      var list = listeners[event]; if (!list) return;" \
    "      if (!cb) { listeners[event] = []; return; }" \
    "      for (var i = list.length - 1; i >= 0; i--) {" \
    "        if (list[i] === cb) list.splice(i, 1);" \
    "      }" \
    "    }," \
    "    _emit: function(event, payload) {" \
    "      var list = (listeners[event] || []).slice();" \
    "      if (list.length === 0) {" \
    "        if (listeners[event]) return;" \
    "        var queued = (earlyEvents[event] = earlyEvents[event] || []);" \
    "        if (queued.length < 32) queued.push(payload);" \
    "        return;" \
    "      }" \
    "      for (var i = 0; i < list.length; i++) {" \
    "        try { list[i](payload); } catch (e) {}" \
    "      }" \
    "    }," \
    "    _resolve: function(msg) {" \
    "      if (msg.ok) settle(msg.id, true, msg.result);" \
    "      else settle(msg.id, false, new Error(msg.error || 'unknown error'));" \
    "    }" \
    "  };" \
    "  window.addEventListener('webview:event', function(e) {" \
    "    var d = e.detail; if (d && d.event) window.typephp._emit(d.event, d.payload);" \
    "  });" \
    "})();"

#if defined(_WIN32)
static const char *TYPEPHP_BRIDGE_JS =
    TYPEPHP_BRIDGE_JS_IMPL("window.chrome.webview.postMessage");
#else
static const char *TYPEPHP_BRIDGE_JS =
    TYPEPHP_BRIDGE_JS_IMPL("window.webkit.messageHandlers.typephp.postMessage");
#endif
