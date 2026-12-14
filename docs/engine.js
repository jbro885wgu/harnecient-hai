/* hai engine, browser port of ops/hai_chat_core.c. Same rules, same ledger rows (2026-11-23: the teach loop, WHY and the levers were ported):
 *   TURN|unix|input|concept|reply|state_after|action|typed|confidence     SAID|unix|turn|text     WHY|unix|turn|reasoning
 *   GRADE|unix|turn_no|concept|reply|grade|reward|punish|day              MARK|unix|word|level
 *   DEFINE|unix|word|meaning|origin   ALIAS|unix|word|concept|origin   SAY|unix|word|text|origin   FORGET|unix|word   PACK|unix|name
 * Weight = (reward+1)/(reward+punish+2), 0.5 with no grades. Weights break ties in matching and order the fallback options.
 * A word hai does not know is ASKED about (state await_meaning) and the next line is stored as its meaning.
 * Replies are never rewritten by learning. Everything is replayed from the ledger rows; nothing lives in memory.
 * Data: the same .pdl files as chat/data/ (copies in docs/data/; case hai_web_parity runs the C engine and this one on the same inputs
 * and requires identical output). Works in a browser (window.HaiEngine) and in node (module.exports). Command line (node docs/engine.js):
 *   turn <datadir> <ledger> <input...> | grade <datadir> <ledger> <0-4> | state <ledger> | stats <datadir> <ledger> | calib <datadir> <ledger>
 *   bank <datadir> <ledger> | viz <datadir> <ledger> | detail <datadir> <ledger> <concept:id|taught:word> | why <ledger> [turn|last] | cmd <datadir> <ledger> <define|alias|say|forget|pack> <arg1> [arg2] | mark <datadir> <ledger> <word> [high|normal]
 * (the same verbs, output and exit codes as the C tool hai_chat; HAI_NOW=<unix> fixes the clock for a test). */
(function (root) {
  "use strict";
  var TMAX = 64;

  function splitKeep(line) {
    return line.replace(/[\r\n]+$/, "").split("|").map(function (f) { return f.replace(/^ +/, "").replace(/ +$/, ""); });
  }

  // printf("%.<d>f") for a double: JS toFixed rounds an exact tie up, C rounds it to even. Only dyadic ties can be exact (k/8, k/32 ...).
  function fmt(x, d) {
    var s = Math.pow(10, d) * x;
    if (Math.abs(x * 1048576 - Math.round(x * 1048576)) < 1e-9 && Math.abs(s - Math.floor(s) - 0.5) < 1e-9) {
      var fl = Math.floor(s), even = (fl % 2 === 0) ? fl : fl + 1;
      return (even / Math.pow(10, d)).toFixed(d);
    }
    return x.toFixed(d);
  }

  function parseData(files) {
    var concepts = [], replies = [], next = [], rules = {}, stops = {};
    files.concepts.split("\n").forEach(function (line) {
      if (line[0] === "#" || line.indexOf("CONCEPT") !== 0) return;
      var f = splitKeep(line);
      if (f.length < 5) return;
      concepts.push({ id: f[1], words: f[2].split(",").map(function (w) { return w.replace(/^ +/, ""); }).filter(function (w) { return w.length; }).slice(0, 16), reply: f[3], label: f[4] });
    });
    files.replies.split("\n").forEach(function (line) {
      if (line[0] === "#" || line.indexOf("REPLY") !== 0) return;
      var f = splitKeep(line);
      if (f.length < 3) return;
      replies.push({ id: f[1], text: f.slice(2).join("|") });
    });
    files.states.split("\n").forEach(function (line) {
      if (line[0] === "#" || line.indexOf("NEXT") !== 0) return;
      var f = splitKeep(line);
      if (f.length < 5) return;
      next.push({ from: f[1], concept: f[2], to: f[3], action: f[4] });
    });
    var seeds = [];
    (files.seeds || "").split("\n").forEach(function (line) {
      if (line[0] === "#" || line.indexOf("SEED") !== 0) return;
      var f = splitKeep(line);
      if (f.length !== 4) return;
      seeds.push({ id: f[1], r: parseFloat(f[2]), p: parseFloat(f[3]) });
    });
    files.rules.split("\n").forEach(function (line) {
      var m = line.match(/^RULE \| ([^|]+?) \| (-?\d+)/);
      if (m) rules[m[1].trim()] = parseInt(m[2], 10);
    });
    (files.stopwords || "").split("\n").forEach(function (line) {
      if (line.indexOf("STOP") !== 0) return;
      var f = splitKeep(line);
      if (f.length >= 2) stops[f[1]] = true;
    });
    if (!rules.input_max || !rules.options_max) throw new Error("setup missing rules");
    seeds.forEach(function (sd) { if (!concepts.some(function (c) { return c.id === sd.id; })) throw new Error("seed refers to an unknown concept: " + sd.id); });
    return { concepts: concepts, replies: replies, next: next, rules: rules, seeds: seeds, stops: stops, packs: files.packs || {} };
  }

  function tokens(s) {
    var out = [], cur = "";
    for (var i = 0; i <= s.length; i++) {
      var c = i < s.length ? s[i] : "";
      if (c && /[A-Za-z0-9]/.test(c)) cur += c.toLowerCase();
      else { if (cur.length && out.length < 64) out.push(cur.slice(0, 63)); cur = ""; }
    }
    return out;
  }

  function idx(arr, key, val) { var k = -1; for (var i = 0; i < arr.length; i++) if (arr[i][key] === val) k = i; return k; }
  function swapRemove(arr, i) { arr[i] = arr[arr.length - 1]; arr.pop(); }

  // One pass over the ledger, like replay() in C (the order of taught, alias, say and marked entries matters: a forget moves the last one into the hole).
  function replay(ledger, today, seeds) {
    var st = { state: "start", name: "", turns: 0, gradesToday: 0, lastConcept: "", lastReply: "", lastGradedTurn: -1,
               concepts: {}, replies: {}, pending: "", taught: [], marked: [], alias: [], say: [], propVerb: "" };
    function add(map, id, rw, pu) { if (!map[id]) map[id] = { r: 0, p: 0 }; map[id].r += rw; map[id].p += pu; }
    function define(word, meaning) {
      var k = idx(st.taught, "word", word);
      if (k < 0 && st.taught.length < TMAX) { st.taught.push({ word: word, meaning: meaning }); return; }
      if (k >= 0) st.taught[k] = { word: word, meaning: meaning };
    }
    (seeds || []).forEach(function (sd) { st.concepts[sd.id] = { r: sd.r, p: sd.p }; });
    ledger.forEach(function (line) {
      var f, k;
      if (line.indexOf("TURN|") === 0) {
        f = splitKeep(line);
        if (f.length < 8) return;
        st.turns++; st.state = f[5]; st.lastConcept = f[3]; st.lastReply = f[4];
        if (f[6] === "store_name") st.name = f[7];
        if (f[6] === "ask_word") st.pending = f[7]; else st.pending = "";
        if (f[6] === "store_meaning" && f[7]) define(f[7], f[2]);
      } else if (line.indexOf("TOOLPROP|") === 0) {
        f = splitKeep(line); if (f.length >= 5) st.propVerb = f[2];      // a write or replace hai proposed (the web engine can only note it)
      } else if (line.indexOf("DEFINE|") === 0) {
        f = splitKeep(line); if (f.length >= 4) define(f[2], f[3]);
      } else if (line.indexOf("ALIAS|") === 0) {
        f = splitKeep(line);
        if (f.length >= 4) { k = idx(st.alias, "word", f[2]); if (k < 0 && st.alias.length < TMAX) st.alias.push({ word: f[2], concept: f[3] }); else if (k >= 0) st.alias[k] = { word: f[2], concept: f[3] }; }
      } else if (line.indexOf("SAY|") === 0) {
        f = splitKeep(line);
        if (f.length >= 4) {
          k = idx(st.say, "word", f[2]);
          if (k < 0 && st.say.length < TMAX) st.say.push({ word: f[2], text: f[3] }); else if (k >= 0) st.say[k] = { word: f[2], text: f[3] };
          if (idx(st.taught, "word", f[2]) < 0) define(f[2], "");
        }
      } else if (line.indexOf("FORGET|") === 0) {
        f = splitKeep(line);
        if (f.length >= 3) {
          k = idx(st.taught, "word", f[2]); if (k >= 0) swapRemove(st.taught, k);
          k = idx(st.alias, "word", f[2]); if (k >= 0) swapRemove(st.alias, k);
          k = idx(st.say, "word", f[2]); if (k >= 0) swapRemove(st.say, k);
          k = st.marked.indexOf(f[2]); if (k >= 0) swapRemove(st.marked, k);
        }
      } else if (line.indexOf("MARK|") === 0) {
        f = splitKeep(line);
        if (f.length < 4) return;
        k = st.marked.indexOf(f[2]);
        if (f[3] === "high") { if (k < 0 && st.marked.length < TMAX) st.marked.push(f[2]); }
        else if (k >= 0) st.marked.splice(k, 1);
      } else if (line.indexOf("GRADE|") === 0) {
        f = splitKeep(line);
        if (f.length < 9) return;
        if (parseInt(f[8], 10) === today) st.gradesToday++;
        st.lastGradedTurn = parseInt(f[2], 10);
        var rw = parseFloat(f[6]), pu = parseFloat(f[7]);
        add(st.concepts, f[3], rw, pu);
        add(st.replies, f[4], rw, pu);
      }
    });
    return st;
  }

  function weightOf(map, id) { var c = map[id]; return c ? (c.r + 1) / (c.r + c.p + 2) : 0.5; }
  function rule(data, key, dflt) { return data.rules[key] !== undefined ? data.rules[key] : dflt; }
  function clean1(s) { return String(s == null ? "" : s).replace(/[|\r\n]/g, " "); }
  function slashes(s) { return s.replace(/[|\n]/g, "/"); }

  // 2026-12-13: ports of the C engine's conversation helpers (ops/hai_chat_core.c); the parity case hai_web_parity holds the two together.
  function looksLikeQuestion(s) {
    var n = s.replace(/[ \t]+$/, "");
    if (n.length > 0 && n.charAt(n.length - 1) === "?") return true;
    var first = (/^[ \t]*([^ \t?]*)/.exec(s)[1] || "").toLowerCase().slice(0, 31);
    return ["what", "who", "whom", "whose", "which", "where", "when", "why", "how", "is", "are", "am", "was", "were", "do", "does", "did", "can", "could", "would", "should", "will"].indexOf(first) >= 0;
  }
  function firstPerson(tok) { return ["my", "i", "im", "me", "we", "mine"].indexOf(tok) >= 0; }
  function reasoningQuestion(toks) {
    if (!toks.length || ["why", "how", "when", "where", "who", "which", "can", "could", "would", "should"].indexOf(toks[0]) < 0) return false;
    var defn = ["explain", "what", "whats", "tell", "mean", "means", "meaning", "define", "describe", "about"];
    for (var t = 0; t < toks.length; t++) if (defn.indexOf(toks[t]) >= 0) return false;
    return true;
  }
  // how many tokens a taught word covers from token t (0 = none); a plural ("s" or "es") may sit on any word; exact is false when a plural was used
  function taughtSpan(toks, t, word) {
    var parts = word.split(" ").filter(function (p) { return p.length; }), n = 0, exact = true;
    for (var i = 0; i < parts.length; i++) {
      if (t + n >= toks.length) return { sp: 0, exact: true };
      var tk = toks[t + n], p = parts[i];
      if (tk !== p) {
        if (!(tk.indexOf(p) === 0 && (tk.slice(p.length) === "s" || tk.slice(p.length) === "es"))) return { sp: 0, exact: true };
        exact = false;
      }
      n++;
    }
    return { sp: n, exact: exact };
  }
  // TOOL calc: a pure function (nothing is run): two whole numbers and an operator word or symbol; "" when it does not apply
  function calc(clean, toks) {
    var v = [], i, t;
    for (t = 0; t < toks.length; t++) {
      if (!/^[0-9]+$/.test(toks[t])) continue;
      if (toks[t].length > 9) return "";
      if (v.length < 2) v.push(BigInt(toks[t]));
    }
    var nums = toks.filter(function (x) { return /^[0-9]+$/.test(x); }).length;
    if (nums !== 2) return "";
    var op = "", from = false;
    for (t = 0; t < toks.length && !op; t++) {
      var w = toks[t];
      if (w === "add" || w === "plus" || w === "added") op = "+";
      else if (w === "minus" || w === "subtract" || w === "subtracted") { op = "-"; from = toks.indexOf("from") >= 0; }
      else if (w === "times" || w === "multiply" || w === "multiplied") op = "*";
      else if (w === "divide" || w === "divided") op = "/";
    }
    if (!op) {
      for (var p = 0; p < clean.length && !op; p++) {
        if (!/[0-9]/.test(clean.charAt(p))) continue;
        while (p < clean.length && /[0-9]/.test(clean.charAt(p))) p++;
        while (clean.charAt(p) === " ") p++;
        if (p < clean.length && "+-*/".indexOf(clean.charAt(p)) >= 0) { var q = p + 1; while (clean.charAt(q) === " ") q++; if (/[0-9]/.test(clean.charAt(q))) op = clean.charAt(p); }
        if (!op) { if (p >= clean.length) break; p--; }
      }
    }
    if (!op) return "";
    var a = v[0], b = v[1]; if (from) { var s = a; a = b; b = s; }
    var oname = op === "+" ? "plus" : op === "-" ? "minus" : op === "*" ? "times" : "divided by";
    if (op === "/" && b === 0n) return "I cannot divide " + a + " by zero.";
    if (op === "/" && a % b !== 0n) return a + " divided by " + b + " is " + (a / b) + " with " + (a % b) + " left over.";
    var r = op === "+" ? a + b : op === "-" ? a - b : op === "*" ? a * b : a / b;
    return a + " " + oname + " " + b + " is " + r + ".";
  }

  // TOOLS (2026-12-14, book/30): the web engine can RECOGNISE a tool phrase (the same grammar as the C engine, so the two answer alike) but never runs one:
  // there are no real folders in a browser, so every tool phrase gets the fixed reply r_tools_off.
  function tlKw(s, w) {
    if (s.p.slice(0, w.length).toLowerCase() !== w) return false;
    var c = s.p.charAt(w.length); if (c && c !== " " && c !== "\t") return false;
    s.p = s.p.slice(w.length).replace(/^[ \t]+/, ""); return true;
  }
  function tlTrim(x) {
    x = x.replace(/[ \t]+$/, "");
    if (x.length >= 2 && ((x[0] === '"' && x[x.length - 1] === '"') || (x[0] === "'" && x[x.length - 1] === "'") || (x[0] === "`" && x[x.length - 1] === "`"))) x = x.slice(1, -1);
    return x;
  }
  function tlPathlike(x) { return x.length > 0 && x.indexOf(" ") < 0 && (x.indexOf(".") >= 0 || x.indexOf("/") >= 0); }
  function tlQuoted(x) { x = x.replace(/[ \t]+$/, ""); return x.length >= 2 && (x[0] === '"' || x[0] === "'" || x[0] === "`") && x[x.length - 1] === x[0]; }
  function tlPathq(x, wasq) { return wasq ? (x.indexOf(".") >= 0 || x.indexOf("/") >= 0) : tlPathlike(x); }
  function toolParse(clean) {
    var s = { p: clean.replace(/^[ \t]+/, "") }, slash = false, rest, hadFile;
    if (s.p.charAt(0) === "/") { slash = true; s.p = s.p.slice(1); }
    tlKw(s, "please");
    if (tlKw(s, "read") || tlKw(s, "cat") || tlKw(s, "open") || tlKw(s, "show")) {
      hadFile = tlKw(s, "file");
      var wasq = tlQuoted(s.p); rest = tlTrim(s.p);
      if (!rest || (rest.indexOf(" ") >= 0 && !wasq)) return null;
      if (!hadFile && !slash && !tlPathq(rest, wasq)) return null;
      return { verb: "read", a1: rest, a2: "" };
    }
    if (tlKw(s, "ls")) { tlKw(s, "in"); var wq = tlQuoted(s.p); rest = tlTrim(s.p); if (rest.indexOf(" ") >= 0 && !wq) return null; return { verb: "ls", a1: rest, a2: "" }; }
    if (tlKw(s, "list")) {
      if (!(tlKw(s, "files") || tlKw(s, "file") || tlKw(s, "folder") || tlKw(s, "directory"))) return null;
      tlKw(s, "in"); var wq2 = tlQuoted(s.p); rest = tlTrim(s.p); if (rest.indexOf(" ") >= 0 && !wq2) return null;
      return { verb: "ls", a1: rest, a2: "" };
    }
    var search = false;
    if (tlKw(s, "grep") || (tlKw(s, "search") && tlKw(s, "for"))) search = true;
    if (search) {
      rest = s.p;
      if (!rest.replace(/^[ \t]+/, "")) return null;
      var pat = "", path = "", q = rest.charAt(0);
      if (q === '"' || q === "'" || q === "`") {
        var e = rest.indexOf(q, 1);
        if (e >= 0) { pat = rest.slice(1, e); var r2 = { p: rest.slice(e + 1).replace(/^[ \t]+/, "") }; tlKw(r2, "in"); path = r2.p; }
      }
      if (!pat) {
        var at = -1, lower = rest.toLowerCase(), from = 0, hit;
        while ((hit = lower.indexOf(" in ", from)) >= 0) { at = hit; from = hit + 4; }
        if (at >= 0 && rest.slice(at + 4).replace(/^[ \t]+/, "").indexOf(" ") < 0) { pat = rest.slice(0, at); path = rest.slice(at + 4).replace(/^[ \t]+/, ""); }
        else pat = rest;
      }
      pat = tlTrim(pat); path = tlTrim(path);
      if (!pat) return null;
      return { verb: "grep", a1: pat, a2: path };
    }
    var isrep = false, iswrite = false;
    if (tlKw(s, "write") || tlKw(s, "create") || tlKw(s, "save")) iswrite = true;
    else if (tlKw(s, "replace")) isrep = true;
    if (iswrite || isrep) {
      hadFile = tlKw(s, "file");
      if (isrep && !hadFile && !slash) return null;
      var k = 0, pth, pq = false, q0 = s.p.charAt(0);
      if (q0 === '"' || q0 === "'" || q0 === "`") { var ce = s.p.indexOf(q0, 1); if (ce >= 0) { pq = true; pth = s.p.slice(1, ce); k = ce + 1; } }
      if (!pq) { while (k < s.p.length && s.p.charAt(k) !== " ") k++; pth = s.p.slice(0, k); }
      var r = { p: s.p.slice(k).replace(/^[ \t]+/, "") };
      if (!tlKw(r, "with") && !tlKw(r, "containing") && !slash) return null;
      if (!pth || (!hadFile && !slash && !tlPathq(pth, pq))) return null;
      return { verb: isrep ? "replace" : "write", a1: tlTrim(pth), a2: tlTrim(r.p) };
    }
    return null;
  }

  // PLANS (2026-12-14, book/30 section 9): recognised, never run in the browser (tools are off there). Mirrors plan_parse in the C engine.
  function planParse(clean) {
    var s = { p: clean.replace(/^[ \t]+/, "") };
    if (s.p.charAt(0) === "/") s.p = s.p.slice(1);
    tlKw(s, "please");
    var kind = 0, def = 0;
    if (tlKw(s, "plans")) return s.p ? 0 : 2;
    if (tlKw(s, "list")) return (tlKw(s, "plans") && !s.p) ? 2 : 0;
    if (tlKw(s, "define")) { if (!tlKw(s, "plan")) return 0; def = 1; }
    else if (tlKw(s, "plan")) def = 2;
    else if (tlKw(s, "show")) { if (!tlKw(s, "plan")) return 0; kind = 3; }
    else if (tlKw(s, "run") || tlKw(s, "do")) { if (!tlKw(s, "plan")) return 0; kind = 4; }
    else if (tlKw(s, "forget") || tlKw(s, "delete")) { if (!tlKw(s, "plan")) return 0; kind = 5; }
    else return 0;
    var k = 0; while (k < s.p.length && /[A-Za-z0-9-]/.test(s.p.charAt(k)) && k < 47) k++;
    if (k === 0 || k > 40) return 0;
    var q = { p: s.p.slice(k).replace(/^[ \t]+/, "") };
    if (def) {
      if (q.p.charAt(0) === ":") q.p = q.p.slice(1); else if (def === 1 && tlKw(q, "as")) { /* ok */ } else return 0;
      q.p = q.p.replace(/^[ \t]+/, "");
      return q.p ? 1 : 0;
    }
    if (kind === 4) return 4;
    return q.p ? 0 : kind;
  }

  function turn(data, ledger, input, now) {
    var clean = clean1(input);
    var cleanFull = clean;      // tool phrases are parsed from the untruncated line, as in C
    if (clean.length > data.rules.input_max) clean = clean.slice(0, data.rules.input_max);
    var st = replay(ledger, 0, data.seeds);
    var toks = tokens(clean), nt = toks.length, best = -1, bestHits = 0, bestW = -1, i, t, c, k;
    function aliased(cid, tok) { return st.alias.some(function (a) { return a.concept === cid && a.word === tok; }); }
    for (c = 0; c < data.concepts.length; c++) {
      var cc = data.concepts[c], hits = 0;
      for (t = 0; t < nt; t++) if (cc.words.indexOf(toks[t]) >= 0) hits++;
      for (t = 0; t < nt; t++) if (aliased(cc.id, toks[t])) hits++;
      var w = weightOf(st.concepts, cc.id);
      if (hits > bestHits || (hits === bestHits && hits > 0 && w > bestW)) { bestHits = hits; best = c; bestW = w; }
    }
    var concept = best >= 0 ? data.concepts[best].id : "none";
    var conf = (nt > 0 && bestHits > 0) ? Math.floor((100 * bestHits / nt) * bestW + 0.5) : 0;
    var why = "";
    if (best >= 0) {
      var m = "";
      for (t = 0; t < nt; t++) {
        var hit = data.concepts[best].words.indexOf(toks[t]) >= 0 || aliased(data.concepts[best].id, toks[t]);
        if (hit && m.length + toks[t].length + 6 < 240) m += (m ? ", " : "") + '"' + toks[t] + '"';
      }
      why = "matched " + m + " as " + data.concepts[best].id + ": " + bestHits + " of " + nt + " words x trust " + fmt(bestW, 2) + " = " + conf + "%";
    } else why = "no word matched any meaning I know";

    var to = "", action = "none";
    for (i = 0; i < data.next.length; i++) {
      var r = data.next[i];
      if (r.from !== st.state) continue;
      if (r.concept !== "*" && r.concept !== concept) continue;
      to = r.to; action = r.action; break;
    }
    if (!to) to = st.state;
    var typed = (action === "store_name" && nt > 0) ? toks[0] : "";
    var replyId = best >= 0 ? data.concepts[best].reply : "r_fallback";
    if (st.state === "await_name" && action === "store_name") replyId = "r_named";
    if (st.state === "done") replyId = "r_done";
    {   // names (2026-12-13): a question is not a name; "my name is X" stores X; "what is my name" recalls it (mirrors the C engine)
      var myNameIs = nt >= 4 && toks[0] === "my" && toks[1] === "name" && toks[2] === "is";
      var askMyName = nt >= 3 && toks[nt - 2] === "my" && toks[nt - 1] === "name" && (toks[0] === "what" || toks[0] === "whats" || toks[0] === "who");
      if (st.state === "await_name" && action === "store_name") {
        if (myNameIs) typed = toks[3];
        else if (askMyName || (nt > 1 && (looksLikeQuestion(clean) || data.stops[toks[0]]))) { action = "none"; typed = ""; replyId = "r_ask_name"; to = "await_name"; }
      } else if (st.state !== "await_name" && st.state !== "done" && st.state !== "await_meaning") {
        if (myNameIs) { action = "store_name"; typed = toks[3]; replyId = "r_named"; to = st.state; }
        else if (askMyName) {
          if (st.name) { replyId = "r_yourname"; action = "none"; to = st.state; }
          else { replyId = "r_noname"; action = "none"; to = "await_name"; }
        }
      }
    }

    var toolDone = false, toolOut = "", toolConcept = "";
    if (st.state !== "await_name" && st.state !== "done") {      // TOOLS: recognised, never run (see toolParse)
      var tp = toolParse(cleanFull) || (planParse(cleanFull) ? { verb: "plan" } : null), awaiting = st.state === "await_confirm", cancelledEarlier = false;
      if (awaiting && tp) { awaiting = false; cancelledEarlier = true; } else if (awaiting) tp = null;
      if (awaiting || tp) {
        toolDone = true; conf = 100; action = "none"; typed = ""; replyId = "r_tool"; to = "idle";
        if (awaiting) { toolOut = st.propVerb ? "OK, I did not change any file. (Say the command again if you still want it.)" : "There was nothing to confirm."; toolConcept = "tool:cancel"; }
        else {
          replyId = "r_tools_off"; to = cancelledEarlier ? "idle" : st.state; conf = 0; toolConcept = "tool:off";
          why = "this is a tool phrase, but tools are off here (no runner or no sandbox is configured), so I said so";
        }
        concept = toolConcept;
      }
    }

    var tword = "", tmean = "";
    if (!toolDone && rule(data, "teach_enabled", 0) > 0 && st.state !== "await_name" && st.state !== "done") {
      var minlen = rule(data, "teach_min_len", 3); if (minlen < 1) minlen = 3;
      var mult = rule(data, "attn_high_mult", 1); if (mult < 1) mult = 1;
      if (st.state === "await_meaning" && st.pending) {
        tword = st.pending; concept = "teach"; to = "idle";
        if (nt === 1 && toks[0] === "skip") { replyId = "r_skipped"; action = "none"; typed = ""; conf = 0; }
        else if (nt > 0 && firstPerson(toks[0])) { replyId = "r_not_meaning"; action = "ask_word"; typed = tword; conf = 0; to = "await_meaning"; }
        else if (looksLikeQuestion(clean)) { replyId = "r_ask_meaning"; action = "ask_word"; typed = tword; conf = 0; to = "await_meaning"; }
        else { replyId = "r_learned"; action = "store_meaning"; typed = tword; tmean = clean; conf = 100; }
        if (action === "store_meaning") why = 'I asked what "' + tword + '" means, so I stored your whole answer as its meaning (certain: you told me)';
        else if (to === "await_meaning") why = 'I asked what "' + tword + '" means, and you gave a question or a statement about yourself instead: that is not a meaning, so I stored nothing and kept asking';
        else why = 'I asked what "' + tword + '" means and you passed, so nothing was stored';
      } else if ((tmean = calc(clean, toks)) !== "") {   // TOOL calc: two numbers and an operator are computed, not looked up
        tword = "calc"; concept = "tool:calc"; replyId = "r_said"; to = st.state; action = "none"; typed = ""; conf = 100;
        why = "two numbers and an operator: I computed it with the calc tool (a pure function, nothing was run)";
      } else {
        var ncontent = 0; for (t = 0; t < nt; t++) if (!data.stops[toks[t]]) ncontent++;
        var hitIdx = -1, hits2 = 0, markedHit = false, bestKey = 0;
        for (t = 0; t < nt; t++) for (k = 0; k < st.taught.length; k++) {
          var spn = taughtSpan(toks, t, st.taught[k].word);
          if (!spn.sp) continue;
          var key = 2 * spn.sp + (spn.exact ? 1 : 0);
          if (key > bestKey) { bestKey = key; hitIdx = k; hits2 = 0; markedHit = false; }
          if (key === bestKey) { hits2++; if (st.marked.indexOf(st.taught[k].word) >= 0) markedHit = true; }
        }
        var bcontent = 0, cmdNamed = false;
        if (best >= 0) for (t = 0; t < nt; t++) {
          var on = data.concepts[best].words.indexOf(toks[t]) >= 0 || aliased(data.concepts[best].id, toks[t]);
          if (on && !data.stops[toks[t]]) bcontent++;
          if (toks[t] === data.concepts[best].id) cmdNamed = true;
        }
        if (hitIdx >= 0 && best < 0 && reasoningQuestion(toks)) {   // a why or how question is not a definition request: say so, name the one word I know
          tword = st.taught[hitIdx].word; tmean = st.taught[hitIdx].meaning;
          concept = "limit"; replyId = "r_limit"; to = st.state; action = "none"; typed = ""; conf = 0;
          why = 'this is a why or how question, not a request for a meaning: I can only say what words mean, so I said that and named the one taught word I found, "' + tword + '"';
        } else if (hitIdx >= 0 && (cmdNamed ? hits2 > bestHits : hits2 >= bcontent)) {
          tword = st.taught[hitIdx].word; tmean = st.taught[hitIdx].meaning;
          concept = "taught:" + tword; replyId = "r_taught"; to = st.state;
          for (k = 0; k < st.say.length; k++) if (st.say[k].word === tword) { replyId = "r_said"; tmean = st.say[k].text; }
          action = "none"; typed = "";
          var tw = weightOf(st.concepts, concept);
          var cv = 100 * hits2 * (markedHit ? mult : 1) / (ncontent > 0 ? ncontent : 1) * tw;
          conf = cv > 100 ? 100 : Math.floor(cv + 0.5);
          why = 'you taught me "' + tword + '"' + (tmean ? "" : " (no meaning, only an answer)") + ": " + hits2 + " hit of " + (ncontent > 0 ? ncontent : 1) + " content words" +
                (markedHit ? " (marked: counts x2 or more)" : "") + " x trust " + fmt(tw, 2) + " = " + conf + "%";
        } else if (best < 0) {
          var pick = -1, pickMarked = false, pickLen = 0;
          for (t = 0; t < nt; t++) {
            if (toks[t].length < minlen || data.stops[toks[t]]) continue;
            var known = data.concepts.some(function (cn) { return cn.words.indexOf(toks[t]) >= 0; }) || st.alias.some(function (a) { return a.word === toks[t]; });
            if (known) continue;
            var mk = st.marked.indexOf(toks[t]) >= 0;
            if (pick < 0 || (mk && !pickMarked) || (mk === pickMarked && toks[t].length > pickLen)) { pick = t; pickMarked = mk; pickLen = toks[t].length; }
          }
          if (pick >= 0) {
            tword = toks[pick]; concept = "ask"; replyId = "r_ask_meaning"; to = "await_meaning"; action = "ask_word"; typed = tword; conf = 0;
            why = '"' + tword + '" is a content word that is not a keyword, an alias or a taught word, so I ask what it means';
          }
        }
      }
    }

    var text = "I don't know that yet.";
    data.replies.some(function (rp) { if (rp.id === replyId) { text = rp.text; return true; } return false; });
    if (toolDone && toolOut) text = toolOut;   // a tool result or cancel is shown as is, with no confidence suffix
    if (tword) { text = text.split("{word}").join(tword); text = text.split("{meaning}").join(tmean); text = text.split("{say}").join(tmean); }
    if (text.indexOf("{name}") >= 0) {
      var who = action === "store_name" ? typed : st.name;
      text = text.replace("{name}", function () { return who; });
    }
    if (replyId === "r_fallback" && why.indexOf("no word matched") === 0) why = "no word matched any meaning I know and there is no new content word to ask about, so I offer my top options";
    if (replyId === "r_fallback") {
      var order = data.concepts.map(function (cn, kk) { return { k: kk, w: weightOf(st.concepts, cn.id) }; });
      order.sort(function (a, b) { return (b.w - a.w) || (a.k - b.k); });
      var opts = order.slice(0, data.rules.options_max).map(function (o, n) { return "[" + (n + 1) + "] " + data.concepts[o.k].label; });
      text = text + " Did you mean: " + opts.join(" ") + "?";
    }
    var row = "TURN|" + now + "|" + clean + "|" + concept + "|" + replyId + "|" + to + "|" + action + "|" + typed + "|" + conf;
    ledger.push(row);
    ledger.push("SAID|" + now + "|" + (st.turns + 1) + "|" + slashes(text));
    ledger.push("WHY|" + now + "|" + (st.turns + 1) + "|" + slashes(why));
    var code = (to === "done" && st.state !== "done") ? 1 : 0;
    return { text: (toolDone && toolOut) ? text : text + " (confidence " + conf + "%)", code: code, row: row };
  }

  // Same checks, same order, same exit codes as hai_chat_grade() in C.
  function grade(data, ledger, g, now) {
    if (!(g >= 0 && g <= 4)) return { code: 4, text: "grade must be 0 to 4" };
    var cap = data.rules.grade_daily_cap, rw = data.rules["grade_" + g + "_reward"], pu = data.rules["grade_" + g + "_punish"];
    if (!cap || cap <= 0) return { code: 2, text: "setup missing rule grade_daily_cap" };
    if (rw === undefined) return { code: 2, text: "setup missing rule grade_" + g + "_reward" };
    if (pu === undefined) return { code: 2, text: "setup missing rule grade_" + g + "_punish" };
    var day = Math.floor(now / 86400);
    var st = replay(ledger, day, data.seeds);
    if (st.turns === 0 || st.lastConcept === "") return { code: 5, text: "no reply to grade yet" };
    if (st.lastGradedTurn === st.turns) return { code: 7, text: "this reply is already graded" };
    if (st.gradesToday >= cap) return { code: 6, text: "daily grade limit reached (" + cap + ")" };
    ledger.push("GRADE|" + now + "|" + st.turns + "|" + st.lastConcept + "|" + st.lastReply + "|" + g + "|" + rw + "|" + pu + "|" + day);
    var after = replay(ledger, day, data.seeds);
    return { code: 0, text: "OK grade " + g + " for " + st.lastReply + " weight=" + fmt(weightOf(after.replies, st.lastReply), 4) };
  }

  function stats(data, ledger) {
    var st = replay(ledger, 0, data.seeds);
    return data.concepts.map(function (c) {
      var k = st.concepts[c.id] || { r: 0, p: 0 };
      return "concept " + c.id + " reward=" + k.r + " punish=" + k.p + " weight=" + fmt((k.r + 1) / (k.r + k.p + 2), 4);
    }).join("\n") + "\n";
  }

  function cleanWord(s) { return (s && /^[A-Za-z0-9]+$/.test(s)) ? s.toLowerCase().slice(0, 63) : ""; }

  // Mark a word as deserving more attention. 0 ok, 4 bad word or level (same texts as C).
  function mark(data, ledger, word, level, now) {
    if (!word || (level !== "high" && level !== "normal")) return { code: 4, text: "usage: /mark <word> [high|normal]" };
    if (!/^[A-Za-z0-9]+$/.test(word)) return { code: 4, text: "a marked word is letters and digits only" };
    var w = word.toLowerCase().slice(0, 63);
    ledger.push("MARK|" + now + "|" + w + "|" + level);
    return { code: 0, text: "OK marked " + w + " " + level };
  }

  // The teaching levers: define | alias | say | forget | pack. Every lever appends rows.
  function cmd(data, ledger, verb, arg1, arg2, now) {
    var turns = replay(ledger, 0, data.seeds).turns, w, t, msg, name;
    function said(m) { ledger.push("SAID|" + now + "|" + turns + "|" + slashes(m)); }
    if (verb === "pack") {
      name = cleanWord(arg1);
      if (!name) return { code: 4, text: "usage: /pack <name>" };
      var body = data.packs[name];
      if (body === undefined) return { code: 4, text: "no pack called " + name };
      ledger.push("PACK|" + now + "|" + name);
      var rows = 0;
      body.split("\n").forEach(function (line) {
        if (line.indexOf("DEFINE") !== 0 && line.indexOf("ALIAS") !== 0 && line.indexOf("SAY") !== 0) return;
        var f = splitKeep(line);
        if (f.length < 3) return;
        var pw = cleanWord(f[1]); if (!pw) return;
        ledger.push(f[0] + "|" + now + "|" + pw + "|" + clean1(f[2]).slice(0, 219) + "|pack:" + name); rows++;
      });
      var pm = "Loaded the " + name + " pack: " + rows + " things taught.";
      said(pm);
      return { code: 0, text: pm };
    }
    w = cleanWord(arg1);
    if (!w) return { code: 4, text: "a word is letters and digits only" };
    if (verb === "define" || verb === "say") {
      t = clean1(arg2).slice(0, 219);
      if (!t) return { code: 4, text: "usage: /" + (verb === "define" ? "teach" : "say") + " <word> = <text>" };
      ledger.push((verb === "define" ? "DEFINE" : "SAY") + "|" + now + "|" + w + "|" + t + "|you");
      msg = verb === "define" ? 'Thank you. I will remember what you said about "' + w + '": ' + t : 'OK. When you mention "' + w + '" I will say: ' + t;
    } else if (verb === "alias") {
      var cid = cleanWord(arg2);
      if (!cid) return { code: 4, text: "usage: /alias <word> = <concept>" };
      if (!data.concepts.some(function (c) { return c.id === cid; })) return { code: 4, text: "I know these meanings to alias to: " + data.concepts.map(function (c) { return c.id; }).join(", ") };
      ledger.push("ALIAS|" + now + "|" + w + "|" + cid + "|you");
      msg = 'OK. "' + w + '" now means the same as ' + cid + " to me.";
    } else if (verb === "forget") {
      ledger.push("FORGET|" + now + "|" + w);
      msg = 'OK. I forgot everything you taught me about "' + w + '".';
    } else return { code: 4, text: "unknown lever " + verb };
    said(msg);
    return { code: 0, text: msg };
  }

  // The bank: everything this agent knows, one line per item (CONCEPT / TAUGHT / ALIAS / SAY), replayed from the ledger.
  function bank(data, ledger) {
    var st = replay(ledger, 0, data.seeds), out = "";
    data.concepts.forEach(function (c) { out += "CONCEPT|" + c.id + "|" + c.words.join(",") + "|" + c.reply + "|" + fmt(weightOf(st.concepts, c.id), 2) + "\n"; });
    st.taught.forEach(function (tt) { out += "TAUGHT|" + tt.word + "|" + tt.meaning + "|" + (st.marked.indexOf(tt.word) >= 0 ? 1 : 0) + "|" + fmt(weightOf(st.concepts, "taught:" + tt.word), 2) + "\n"; });
    st.alias.forEach(function (a) { out += "ALIAS|" + a.word + "|" + a.concept + "\n"; });
    st.say.forEach(function (s) { out += "SAY|" + s.word + "|" + s.text + "\n"; });
    return out;
  }

  // The dashboard data, one line per point (same lines as hai_chat viz in C): CONF|turn|confidence|concept  KNOW|turn|taught|aliases|says|marked  TRUST|id|weight|reward|punish  CAL|lo|hi|n|good|rate|mean_conf.
  function viz(data, ledger) {
    var out = "", i, st;
    for (i = 0; i < ledger.length; i++) {
      if (ledger[i].indexOf("TURN|") !== 0) continue;
      var f = splitKeep(ledger[i]);
      if (f.length < 8) continue;
      st = replay(ledger.slice(0, i + 1), 0, data.seeds);
      out += "CONF|" + st.turns + "|" + (f.length >= 9 ? (parseInt(f[8], 10) || 0) : 0) + "|" + f[3] + "\n";
      out += "KNOW|" + st.turns + "|" + st.taught.length + "|" + st.alias.length + "|" + st.say.length + "|" + st.marked.length + "\n";
    }
    st = replay(ledger, 0, data.seeds);
    function tr(id) { var k = st.concepts[id] || { r: 0, p: 0 }; return "TRUST|" + id + "|" + fmt(weightOf(st.concepts, id), 2) + "|" + k.r + "|" + k.p + "\n"; }
    data.concepts.forEach(function (c) { out += tr(c.id); });
    st.taught.forEach(function (tt) { out += tr("taught:" + tt.word); });
    var cal = calibration(data, ledger);
    if (cal.code === 0) cal.text.split("\n").forEach(function (ln) {
      var m = ln.match(/^BIN lo=(\d+) hi=(\d+) n=(\d+) good=(\d+) rate=([\d.]+) mean_conf=([\d.]+)$/);
      if (m) out += "CAL|" + m[1] + "|" + m[2] + "|" + m[3] + "|" + m[4] + "|" + m[5] + "|" + m[6] + "\n";
    });
    return out;
  }

  // Everything about ONE item (same lines as hai_chat detail in C): item = "concept:<id>" or "taught:<word>".
  function detail(data, ledger, item) {
    var key, isConcept = false, i;
    if (item.indexOf("concept:") === 0) { key = item.slice(8); isConcept = true; }
    else if (item.indexOf("taught:") === 0) key = item;
    else return { code: 4, text: "no such item" };
    var r = 0, p = 0, uses = 0, grades = 0, body = "", turns = 0;
    (data.seeds || []).forEach(function (sd) { if (sd.id === key) { r = sd.r; p = sd.p; } });
    ledger.forEach(function (line) {
      var f;
      if (line.indexOf("TURN|") === 0) {
        f = splitKeep(line);
        if (f.length < 8) return;
        turns++;
        if (f[3] === key) { body += "USE|" + turns + "|" + (f.length >= 9 ? (parseInt(f[8], 10) || 0) : 0) + "|" + f[2].slice(0, 60) + "\n"; uses++; }
      } else if (line.indexOf("GRADE|") === 0) {
        f = splitKeep(line);
        if (f.length < 9) return;
        if (f[3] === key) { r += parseFloat(f[6]); p += parseFloat(f[7]); grades++; body += "HIST|" + grades + "|" + parseInt(f[2], 10) + "|" + parseInt(f[5], 10) + "|" + fmt((r + 1) / (r + p + 2), 2) + "\n"; }
      }
    });
    var st = replay(ledger, 0, data.seeds), head = "", w = (st.concepts[key] || { r: 0, p: 0 });
    if (isConcept) {
      var c = null; data.concepts.forEach(function (cn) { if (cn.id === key) c = cn; });
      if (!c) return { code: 4, text: "no such item" };
      head = "ITEM|concept|" + key + "|" + c.words.join(",") + "|" + c.reply + "|" + fmt(weightOf(st.concepts, key), 2) + "\n";
      st.alias.forEach(function (a) { if (a.concept === key) head += "ALIAS|" + a.word + "\n"; });
    } else {
      var word = key.slice(7), ti = idx(st.taught, "word", word);
      if (ti < 0) return { code: 4, text: "no such item" };
      head = "ITEM|taught|" + word + "|" + st.taught[ti].meaning + "|" + (st.marked.indexOf(word) >= 0 ? 1 : 0) + "|" + fmt(weightOf(st.concepts, key), 2) + "\n";
      st.say.forEach(function (sy) { if (sy.word === word) head += "SAY|" + sy.text + "\n"; });
    }
    return { code: 0, text: head + body + "SUM|" + uses + "|" + grades + "|" + w.r + "|" + w.p + "\n" };
  }

  // hai_chat why: what you said and why hai answered as it did (turn number, or -1 for the last).
  function why(ledger, want) {
    var turnNo = 0, inp = "", w = "", found = false;
    for (var i = 0; i < ledger.length; i++) {
      var line = ledger[i].replace(/[\r\n]+$/, "");
      if (line.indexOf("TURN|") === 0) { turnNo++; var p = line.indexOf("|", 5); if (p >= 0) { var e = line.indexOf("|", p + 1); inp = line.slice(p + 1, e >= 0 ? e : undefined); } }
      else if (line.indexOf("WHY|") === 0 && (want < 0 || turnNo === want)) {
        var p1 = line.indexOf("|", 4), p2 = p1 >= 0 ? line.indexOf("|", p1 + 1) : -1;
        w = p2 >= 0 ? line.slice(p2 + 1) : ""; found = true; if (want >= 0) break;
      }
    }
    if (!found) return { code: 1, text: "no WHY row (older ledger, or no such turn)" };
    return { code: 0, text: "you said: " + inp + "\nwhy: " + w };
  }

  // Calibration: JS port of hai_chat_calibration in C (same bins, same rule rows, same output text).
  function calibration(data, ledger) {
    var width = data.rules.calib_bin_width, goodMin = data.rules.good_min_grade;
    if (!width || width > 100) return { code: 2, text: "setup missing or bad rule calib_bin_width" };
    if (goodMin === undefined) return { code: 2, text: "setup missing rule good_min_grade" };
    var conf = [], turns = 0, bn = [], bg = [], bsum = [], b, i;
    for (b = 0; b < 101; b++) { bn.push(0); bg.push(0); bsum.push(0); }
    ledger.forEach(function (line) {
      if (line.indexOf("TURN|") === 0) {
        var f = splitKeep(line);
        if (f.length < 9) return;
        conf[turns] = parseInt(f[8], 10); turns++;
      } else if (line.indexOf("GRADE|") === 0) {
        var g = splitKeep(line);
        if (g.length < 9) return;
        var t = parseInt(g[2], 10), gr = parseInt(g[5], 10);
        if (t < 1 || t > 4096 || conf[t - 1] === undefined) return;
        var c = conf[t - 1];
        var bin = Math.min(100, Math.floor(c / width));
        bn[bin]++; bsum[bin] += c; if (gr >= goodMin) bg[bin]++;
      }
    });
    var total = 0; for (i = 0; i < 101; i++) total += bn[i];
    var ece = 0, out = "";
    for (b = 0; b < 101; b++) {
      if (bn[b] === 0) continue;
      var lo = b * width, hi = Math.min(100, lo + width - 1);
      var rate = bg[b] / bn[b], meanc = bsum[b] / bn[b] / 100;
      ece += (bn[b] / total) * (rate > meanc ? rate - meanc : meanc - rate);
      out += "BIN lo=" + lo + " hi=" + hi + " n=" + bn[b] + " good=" + bg[b] + " rate=" + fmt(rate, 4) + " mean_conf=" + fmt(meanc, 4) + "\n";
    }
    out += "ECE=" + fmt(ece, 4) + " graded=" + total + "\n";
    return { code: 0, text: out };
  }

  // One typed line, as the window's hai_send does it: slash levers, /grade, /mark, otherwise one chat turn. Returns {text, code}.
  function send(data, ledger, line, now) {
    var t = String(line == null ? "" : line).replace(/^\s+|\s+$/g, "");
    var m;
    if ((m = t.match(/^\/grade (.*)$/))) { if (!/^-?\d+$/.test(m[1])) return { code: 4, text: "grade must be 0 to 4" }; return grade(data, ledger, parseInt(m[1], 10), now); }
    var levers = [["/teach ", "define"], ["/alias ", "alias"], ["/say ", "say"], ["/forget ", "forget"], ["/pack ", "pack"]];
    for (var i = 0; i < levers.length; i++) {
      if (t.indexOf(levers[i][0]) !== 0) continue;
      var rest = t.slice(levers[i][0].length), eq = rest.indexOf(" = "), a1 = rest, a2 = "";
      if (eq >= 0) { a1 = rest.slice(0, eq); a2 = rest.slice(eq + 3); }
      return cmd(data, ledger, levers[i][1], a1, a2, now);
    }
    if ((m = t.match(/^\/mark (\S+)(?: (\S+))?/))) return mark(data, ledger, m[1], m[2] || "high", now);
    var r = turn(data, ledger, t, now);
    return { text: r.text, code: r.code === 1 ? 0 : r.code };
  }

  var api = { parseData: parseData, turn: turn, grade: grade, stats: stats, calibration: calibration, replay: replay, tokens: tokens,
              mark: mark, cmd: cmd, bank: bank, why: why, send: send, fmt: fmt, viz: viz, detail: detail };
  if (typeof module !== "undefined" && module.exports) {
    module.exports = api;
    if (require.main === module) {
      var fs = require("fs"), a = process.argv.slice(2), v = a[0];
      var now = process.env.HAI_NOW ? parseInt(process.env.HAI_NOW, 10) : Math.floor(Date.now() / 1000);
      var rd = function (p) { try { return fs.readFileSync(p, "utf8"); } catch (e) { return ""; } };
      var load = function (dir) {
        var packs = {}; try { fs.readdirSync(dir + "/packs").forEach(function (n) { if (/\.pdl$/.test(n)) packs[n.slice(0, -4)] = rd(dir + "/packs/" + n); }); } catch (e) {}
        return parseData({ concepts: rd(dir + "/concepts.pdl"), replies: rd(dir + "/replies.pdl"), states: rd(dir + "/states.pdl"), rules: rd(dir + "/chat_rules.pdl"), seeds: rd(dir + "/seeds.pdl"), stopwords: rd(dir + "/stopwords.pdl"), packs: packs });
      };
      var led = function (p) { var s = rd(p); return s ? s.split("\n").filter(function (l) { return l.length; }) : []; };
      var save = function (p, before, after) { if (after.length > before) fs.appendFileSync(p, after.slice(before).join("\n") + "\n"); };
      var done = function (r) { process.stdout.write(r.text + (/\n$/.test(r.text) ? "" : "\n")); process.exit(r.code); };
      var run = function (f) { try { f(); } catch (e) { process.stdout.write("setup missing: " + e.message + "\n"); process.exit(2); } };
      run(function () {
        if (v === "turn" && a.length >= 4) { var d = load(a[1]), l = led(a[2]), n = l.length, r = turn(d, l, a.slice(3).join(" "), now); save(a[2], n, l); done(r); }
        else if (v === "grade" && a.length === 4) { var d2 = load(a[1]), l2 = led(a[2]), n2 = l2.length, r2 = grade(d2, l2, /^\d+$/.test(a[3]) ? parseInt(a[3], 10) : -1, now); save(a[2], n2, l2); done(r2); }
        else if (v === "state" && a.length === 2) { var s = replay(led(a[1]), 0, []); done({ code: 0, text: "state=" + s.state + " name=" + s.name }); }
        else if (v === "stats" && a.length === 3) done({ code: 0, text: stats(load(a[1]), led(a[2])) });
        else if (v === "calib" && a.length === 3) done(calibration(load(a[1]), led(a[2])));
        else if (v === "detail" && a.length === 4) done(detail(load(a[1]), led(a[2]), a[3]));
        else if (v === "viz" && a.length === 3) done({ code: 0, text: viz(load(a[1]), led(a[2])) });
        else if (v === "bank" && a.length === 3) done({ code: 0, text: bank(load(a[1]), led(a[2])) });
        else if (v === "why" && a.length >= 2) done(why(led(a[1]), (a[2] && a[2] !== "last") ? parseInt(a[2], 10) : -1));
        else if (v === "cmd" && a.length >= 5) { var d3 = load(a[1]), l3 = led(a[2]), n3 = l3.length, r3 = cmd(d3, l3, a[3], a[4], a[5] || "", now); save(a[2], n3, l3); done(r3); }
        else if (v === "mark" && a.length >= 4) { var d4 = load(a[1]), l4 = led(a[2]), n4 = l4.length, r4 = mark(d4, l4, a[3], a[4] || "high", now); save(a[2], n4, l4); done(r4); }
        else { process.stderr.write("usage: engine.js turn|grade|state|stats|calib|bank|why|cmd|mark ...\n"); process.exit(8); }
      });
    }
  } else root.HaiEngine = api;
})(typeof window !== "undefined" ? window : globalThis);
