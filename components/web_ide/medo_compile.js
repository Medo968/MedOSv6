/**
 * Medo DSL — browser-side compiler (MedOS v6: Franco-Arabic + MAS2 + Const Folding)
 * =================================================================================
 * Compiles .medo source -> compact MAS2 binary AST (36 B/node, i32/f32)
 * with compile-time constant folding so the ESP32 does minimal work.
 */
(function (root) {
  'use strict';

  /* ── Node kind / op ordinals — MUST match medo_parser.h exactly ── */
  const KIND = {
    PROGRAM: 0, BLOCK: 1, VAR_DECL: 2, MEMBER_ASSIGN: 3, FUNC_DECL: 4,
    USE_BLOCK: 5, ENUM_DECL: 6, IF: 7, FOR: 8, BREAK: 9, RETURN: 10,
    DO_CHAIN: 11, EXPR_STMT: 12, LITERAL_INT: 13, LITERAL_FLOAT: 14,
    LITERAL_STRING: 15, LITERAL_BOOL: 16, LITERAL_NULL: 17, IDENT: 18,
    MEMBER: 19, CALL: 20, BINOP: 21, UNOP: 22,
  };
  const OP = {
    ADD: 0, SUB: 1, MUL: 2, DIV: 3, POW: 4, EQ: 5, NEQ: 6,
    LT: 7, GT: 8, LE: 9, GE: 10, AND: 11, OR: 12, NEG: 13,
  };

  /* ═══════════════════════════════════════════════════════════
     LEXER (English + Franco-Arabic aliases)
     ═══════════════════════════════════════════════════════════ */
  const TOK = {
    EOF: 0, IDENT: 1, INT: 2, FLOAT: 3, STRING: 4, TRUE: 5, FALSE: 6, NULL: 7,
    USE: 8, IS: 9, TOOL: 10, INPUT: 11, OUT: 12, IF: 13, THEN: 14, ELIF: 15,
    ELSE: 16, FOR: 17, BREAK: 18, RETURN: 19, MAKE: 20, ENUM: 21, DO: 22,
    WA: 23, OW: 24, LA: 25,
    LBRACE: 30, RBRACE: 31, LPAREN: 32, RPAREN: 33, LBRACKET: 34, RBRACKET: 35,
    COMMA: 36, SEMI: 37, COLON: 38, DOT: 39, PLUS: 40, MINUS: 41, STAR: 42,
    SLASH: 43, CARET: 44, EQ: 45, NEQ: 46, LT: 47, GT: 48, LE: 49, GE: 50,
  };

  const KEYWORDS = {
    // Original keywords (kept for full compatibility)
    use: TOK.USE, is: TOK.IS, tool: TOK.TOOL, input: TOK.INPUT, out: TOK.OUT,
    if: TOK.IF, then: TOK.THEN, elif: TOK.ELIF, else: TOK.ELSE, for: TOK.FOR,
    break: TOK.BREAK, return: TOK.RETURN, make: TOK.MAKE, Enum: TOK.ENUM,
    do: TOK.DO, wa: TOK.WA, ow: TOK.OW, la: TOK.LA, true: TOK.TRUE, false: TOK.FALSE,

    // Franco-Arabic aliases
    estakhdem: TOK.USE, hat: TOK.USE,
    be: TOK.IS, yb2a: TOK.IS, khaliha: TOK.IS,
    fann: TOK.TOOL, '3amel': TOK.TOOL,
    law: TOK.IF,
    sa3etha: TOK.THEN,
    aw_law: TOK.ELIF,
    walla: TOK.ELSE, gher_keda: TOK.ELSE,
    karrar: TOK.FOR, tool_ma: TOK.FOR,
    wa2af: TOK.BREAK, khlas: TOK.BREAK,
    ragga3: TOK.RETURN,
    a3mel: TOK.MAKE, sana3: TOK.MAKE,
    nafez: TOK.DO,
    aw: TOK.OW,
    mosh: TOK.LA,
    sa7: TOK.TRUE, aywa: TOK.TRUE,
    ghalat: TOK.FALSE, la2: TOK.FALSE,
    fady: TOK.NULL, wala_7aga: TOK.NULL,
  };

  function isIdentStart(c) { return c !== undefined && /[A-Za-z_]/.test(c); }
  function isIdentChar(c)  { return c !== undefined && /[A-Za-z0-9_]/.test(c); }
  function isDigit(c)      { return c !== undefined && c >= '0' && c <= '9'; }

  function lex(src) {
    const tokens = [];
    let pos = 0, line = 1;
    const len = src.length;
    const peek = (off) => src[pos + (off || 0)];
    const advance = () => { const c = src[pos++]; if (c === '\n') line++; return c; };
    const emit = (type, extra) => tokens.push(Object.assign({ type, line }, extra));

    function err(msg) { const e = new Error(`line ${line}: ${msg}`); e.medoLex = true; throw e; }

    while (pos < len) {
      const c = peek();

      if (c === ' ' || c === '\t' || c === '\r' || c === '\n') { advance(); continue; }

      // Word-boundary-safe a7a comment (no longer breaks identifiers like a7a_val)
      if (src.substr(pos, 3) === 'a7a' && !isIdentChar(peek(3))) {
        advance(); advance(); advance();
        while (pos < len && peek() !== '\n') advance();
        continue;
      }

      if (c === '/') {
        const n = peek(1);
        if (n === '/' || n === 'x') {
          advance(); advance();
          while (pos < len && peek() !== '\n') advance();
          continue;
        }
        if (n === '0') { advance(); advance(); emit(TOK.NULL); continue; }
        if (n === 'n') { advance(); advance(); continue; }
        advance(); emit(TOK.SLASH); continue;
      }

      // Franco keyword starting with '3' (e.g., 3amel)
      if (c === '3' && src.substr(pos, 5) === '3amel' && !isIdentChar(peek(5))) {
        pos += 5;
        emit(TOK.TOOL, { text: '3amel' });
        continue;
      }

      if (isDigit(c)) {
        const start = pos;
        let isFloat = false;
        while (isDigit(peek())) advance();
        if (peek() === '.' && isDigit(peek(1))) {
          isFloat = true; advance();
          while (isDigit(peek())) advance();
        }
        const text = src.slice(start, pos);
        if (isFloat) emit(TOK.FLOAT, { float_val: parseFloat(text) });
        else emit(TOK.INT, { int_val: parseInt(text, 10) | 0 });
        continue;
      }

      if (c === '"') {
        advance();
        let out = '';
        while (pos < len && peek() !== '"') {
          let ch = advance();
          if (ch === '\\' && pos < len) {
            const esc = advance();
            if (esc === 'n') ch = '\n';
            else if (esc === 't') ch = '\t';
            else if (esc === '"') ch = '"';
            else if (esc === '\\') ch = '\\';
            else ch = esc;
          }
          out += ch;
        }
        if (pos >= len) err('unterminated string');
        advance();
        emit(TOK.STRING, { text: out });
        continue;
      }

      if (isIdentStart(c)) {
        const start = pos;
        while (isIdentChar(peek())) advance();
        const text = src.slice(start, pos);
        const kw = Object.prototype.hasOwnProperty.call(KEYWORDS, text) ? KEYWORDS[text] : TOK.IDENT;
        emit(kw, { text });
        continue;
      }

      switch (c) {
        case '{': advance(); emit(TOK.LBRACE); continue;
        case '}': advance(); emit(TOK.RBRACE); continue;
        case '(': advance(); emit(TOK.LPAREN); continue;
        case ')': advance(); emit(TOK.RPAREN); continue;
        case '[': advance(); emit(TOK.LBRACKET); continue;
        case ']': advance(); emit(TOK.RBRACKET); continue;
        case ',': advance(); emit(TOK.COMMA); continue;
        case ';': advance(); emit(TOK.SEMI); continue;
        case ':': advance(); emit(TOK.COLON); continue;
        case '.': advance(); emit(TOK.DOT); continue;
        case '+': advance(); emit(TOK.PLUS); continue;
        case '-': advance(); emit(TOK.MINUS); continue;
        case '*': advance(); emit(TOK.STAR); continue;
        case '^': advance(); emit(TOK.CARET); continue;
        case '=': advance(); if (peek() === '=') advance(); emit(TOK.EQ); continue;
        case '!':
          if (peek(1) === '=') { advance(); advance(); emit(TOK.NEQ); continue; }
          break;
        case '<': advance(); if (peek() === '=') { advance(); emit(TOK.LE); } else emit(TOK.LT); continue;
        case '>': advance(); if (peek() === '=') { advance(); emit(TOK.GE); } else emit(TOK.GT); continue;
        default: break;
      }

      err(`unexpected character '${c}'`);
    }

    tokens.push({ type: TOK.EOF, line });
    return tokens;
  }

  /* ═══════════════════════════════════════════════════════════
     PARSER (with compile-time constant folding)
     ═══════════════════════════════════════════════════════════ */
  function parse(tokens) {
    let pos = 0;
    const nodes = [];

    const cur = () => tokens[pos];
    const check = (t) => cur().type === t;
    const advance = () => { const t = cur(); if (t.type !== TOK.EOF) pos++; return t; };
    function err(msg) { const e = new Error(`line ${cur().line}: ${msg}`); e.medoParse = true; throw e; }
    function expect(t, what) { if (check(t)) { advance(); return true; } err(what); return false; }

    function newNode(kind) {
      const n = { idx: nodes.length, kind, line: cur().line, op: null, int_val: 0,
                  float_val: 0, bool_val: false, str_val: null, name: null,
                  a: null, b: null, c: null, list: null, branches: null,
                  params: null, param_count: 0 };
      nodes.push(n);
      return n;
    }

    function foldBinop(op, left, right) {
      if (left.kind === KIND.LITERAL_INT && right.kind === KIND.LITERAL_INT) {
        const a = left.int_val | 0, b = right.int_val | 0;
        if (op === OP.ADD) { const n = newNode(KIND.LITERAL_INT); n.int_val = (a + b) | 0; return n; }
        if (op === OP.SUB) { const n = newNode(KIND.LITERAL_INT); n.int_val = (a - b) | 0; return n; }
        if (op === OP.MUL) { const n = newNode(KIND.LITERAL_INT); n.int_val = Math.imul(a, b); return n; }
        if (op === OP.DIV) { const n = newNode(KIND.LITERAL_INT); n.int_val = b === 0 ? 0 : (a / b) | 0; return n; }
        if (op === OP.POW && b >= 0 && b <= 16) { const n = newNode(KIND.LITERAL_INT); n.int_val = Math.pow(a, b) | 0; return n; }
        if (op === OP.EQ)  { const n = newNode(KIND.LITERAL_BOOL); n.bool_val = a === b; return n; }
        if (op === OP.NEQ) { const n = newNode(KIND.LITERAL_BOOL); n.bool_val = a !== b; return n; }
        if (op === OP.LT)  { const n = newNode(KIND.LITERAL_BOOL); n.bool_val = a < b; return n; }
        if (op === OP.GT)  { const n = newNode(KIND.LITERAL_BOOL); n.bool_val = a > b; return n; }
        if (op === OP.LE)  { const n = newNode(KIND.LITERAL_BOOL); n.bool_val = a <= b; return n; }
        if (op === OP.GE)  { const n = newNode(KIND.LITERAL_BOOL); n.bool_val = a >= b; return n; }
      }
      const n = newNode(KIND.BINOP);
      n.op = op; n.a = left; n.b = right;
      return n;
    }

    function parseCallArgs(callee) {
      const n = newNode(KIND.CALL);
      n.a = callee; n.list = [];
      advance();
      if (!check(TOK.RPAREN)) {
        for (;;) {
          n.list.push(parseExpr());
          if (check(TOK.COMMA)) { advance(); continue; }
          break;
        }
      }
      expect(TOK.RPAREN, "expected ')' after call arguments");
      return n;
    }

    function parsePrimary() {
      const t = cur();
      switch (t.type) {
        case TOK.INT: { const n = newNode(KIND.LITERAL_INT); n.int_val = t.int_val | 0; advance(); return n; }
        case TOK.FLOAT: { const n = newNode(KIND.LITERAL_FLOAT); n.float_val = t.float_val; advance(); return n; }
        case TOK.STRING: { const n = newNode(KIND.LITERAL_STRING); n.str_val = t.text; advance(); return n; }
        case TOK.TRUE: { const n = newNode(KIND.LITERAL_BOOL); n.bool_val = true; advance(); return n; }
        case TOK.FALSE: { const n = newNode(KIND.LITERAL_BOOL); n.bool_val = false; advance(); return n; }
        case TOK.NULL: { const n = newNode(KIND.LITERAL_NULL); advance(); return n; }
        case TOK.IDENT: { const n = newNode(KIND.IDENT); n.name = t.text; advance(); return n; }
        case TOK.LPAREN: { advance(); const inner = parseExpr(); expect(TOK.RPAREN, "expected ')'"); return inner; }
        default: err('expected an expression'); advance(); return newNode(KIND.LITERAL_NULL);
      }
    }

    function parsePostfix() {
      let n = parsePrimary();
      for (;;) {
        if (check(TOK.DOT)) {
          advance();
          if (!check(TOK.IDENT)) { err("expected field name after '.'"); break; }
          const m = newNode(KIND.MEMBER);
          m.a = n; m.name = cur().text; advance();
          n = m;
        } else if (check(TOK.LPAREN)) {
          n = parseCallArgs(n);
        } else break;
      }
      return n;
    }

    function parseUnary() {
      if (check(TOK.MINUS)) {
        advance();
        const inner = parseUnary();
        if (inner.kind === KIND.LITERAL_INT) {
          inner.int_val = (-inner.int_val) | 0;
          return inner;
        }
        if (inner.kind === KIND.LITERAL_FLOAT) {
          inner.float_val = -inner.float_val;
          return inner;
        }
        const n = newNode(KIND.UNOP);
        n.op = OP.NEG; n.a = inner;
        return n;
      }
      return parsePostfix();
    }

    function parsePower() {
      const base = parseUnary();
      if (check(TOK.CARET)) { advance(); return foldBinop(OP.POW, base, parsePower()); }
      return base;
    }

    function parseFactor() {
      let n = parsePower();
      while (check(TOK.STAR) || check(TOK.SLASH)) {
        const op = check(TOK.STAR) ? OP.MUL : OP.DIV;
        advance();
        n = foldBinop(op, n, parsePower());
      }
      return n;
    }

    function parseTerm() {
      let n = parseFactor();
      while (check(TOK.PLUS) || check(TOK.MINUS)) {
        const op = check(TOK.PLUS) ? OP.ADD : OP.SUB;
        advance();
        n = foldBinop(op, n, parseFactor());
      }
      return n;
    }

    function parseCompare() {
      let n = parseTerm();
      while (check(TOK.EQ) || check(TOK.NEQ) || check(TOK.LT) || check(TOK.GT) || check(TOK.LE) || check(TOK.GE)) {
        const map = { [TOK.EQ]: OP.EQ, [TOK.NEQ]: OP.NEQ, [TOK.LT]: OP.LT, [TOK.GT]: OP.GT, [TOK.LE]: OP.LE, [TOK.GE]: OP.GE };
        const op = map[cur().type];
        advance();
        n = foldBinop(op, n, parseTerm());
      }
      return n;
    }

    function parseLogicAnd() {
      let n = parseCompare();
      while (check(TOK.WA)) { advance(); n = foldBinop(OP.AND, n, parseCompare()); }
      return n;
    }

    function parseLogicOr() {
      let n = parseLogicAnd();
      while (check(TOK.OW)) { advance(); n = foldBinop(OP.OR, n, parseLogicAnd()); }
      return n;
    }

    function parseExpr() { return parseLogicOr(); }

    function parseBlock() {
      expect(TOK.LBRACE, "expected '{'");
      const n = newNode(KIND.BLOCK);
      n.list = [];
      while (!check(TOK.RBRACE) && !check(TOK.EOF)) n.list.push(parseStatement());
      expect(TOK.RBRACE, "expected '}'");
      return n;
    }

    function parseStatement() {
      if (check(TOK.USE)) {
        advance();
        const name = check(TOK.IDENT) ? cur().text : '';
        expect(TOK.IDENT, "expected hardware name after 'use'");
        const n = newNode(KIND.USE_BLOCK);
        n.name = name; n.list = [];
        expect(TOK.LBRACE, "expected '{'");
        while (!check(TOK.RBRACE) && !check(TOK.EOF)) n.list.push(parseStatement());
        expect(TOK.RBRACE, "expected '}'");
        return n;
      }
      if (check(TOK.TOOL)) {
        advance();
        const name = check(TOK.IDENT) ? cur().text : '';
        expect(TOK.IDENT, "expected function name");
        const n = newNode(KIND.FUNC_DECL);
        n.name = name; n.params = [];
        if (check(TOK.LPAREN)) {
          advance();
          if (!check(TOK.RPAREN)) {
            for (;;) {
              if (!check(TOK.IDENT)) err("expected parameter name");
              n.params.push(cur().text); advance();
              if (check(TOK.COMMA)) { advance(); continue; }
              break;
            }
          }
          expect(TOK.RPAREN, "expected ')'");
        }
        n.param_count = n.params.length;
        n.a = parseBlock();
        return n;
      }
      if (check(TOK.IF)) {
        advance();
        const n = newNode(KIND.IF);
        n.branches = [];
        const cond = parseExpr();
        if (check(TOK.THEN)) advance();
        n.branches.push({ cond, block: parseBlock() });
        while (check(TOK.ELIF)) {
          advance();
          const c = parseExpr();
          if (check(TOK.THEN)) advance();
          n.branches.push({ cond: c, block: parseBlock() });
        }
        if (check(TOK.ELSE)) {
          advance();
          n.branches.push({ cond: null, block: parseBlock() });
        }
        return n;
      }
      if (check(TOK.FOR)) {
        advance();
        const n = newNode(KIND.FOR);
        n.a = parseExpr();
        n.b = parseBlock();
        return n;
      }
      if (check(TOK.BREAK)) { advance(); if (check(TOK.SEMI)) advance(); return newNode(KIND.BREAK); }
      if (check(TOK.RETURN)) {
        advance();
        const n = newNode(KIND.RETURN);
        if (!check(TOK.SEMI) && !check(TOK.RBRACE)) n.a = parseExpr();
        if (check(TOK.SEMI)) advance();
        return n;
      }
      if (check(TOK.DO)) {
        advance();
        const n = newNode(KIND.DO_CHAIN);
        n.list = [];
        expect(TOK.LBRACE, "expected '{'");
        while (!check(TOK.RBRACE) && !check(TOK.EOF)) n.list.push(parseStatement());
        expect(TOK.RBRACE, "expected '}'");
        return n;
      }
      if (check(TOK.ENUM)) {
        advance();
        const n = newNode(KIND.ENUM_DECL);
        n.name = check(TOK.IDENT) ? cur().text : '';
        if (check(TOK.IDENT)) advance();
        if (check(TOK.LBRACE)) {
          advance();
          while (!check(TOK.RBRACE) && !check(TOK.EOF)) advance();
          expect(TOK.RBRACE, "expected '}'");
        }
        return n;
      }
      const expr = parseExpr();
      if (check(TOK.IS)) {
        advance();
        const value = parseExpr();
        if (check(TOK.SEMI)) advance();
        if (expr.kind === KIND.IDENT) {
          const n = newNode(KIND.VAR_DECL);
          n.name = expr.name; n.a = value;
          return n;
        } else if (expr.kind === KIND.MEMBER) {
          const n = newNode(KIND.MEMBER_ASSIGN);
          n.a = expr.a; n.name = expr.name; n.b = value;
          return n;
        }
        err("left-hand side of 'is'/'be' must be a name or object.field");
        return expr;
      }
      if (check(TOK.SEMI)) advance();
      const n = newNode(KIND.EXPR_STMT);
      n.a = expr;
      return n;
    }

    const prog = newNode(KIND.PROGRAM);
    prog.list = [];
    while (!check(TOK.EOF)) prog.list.push(parseStatement());
    return { root: prog, nodes };
  }

  /* ═══════════════════════════════════════════════════════════
     SERIALIZER — compact MAS2 (36 B/node, i32/f32 — 38% smaller)
     ═══════════════════════════════════════════════════════════ */
  function serialize(nodes, rootIdx) {
    const strMap = new Map();
    const strChunks = [];
    let strLen = 0;
    function internStr(s) {
      if (s === null || s === undefined) return -1;
      if (strMap.has(s)) return strMap.get(s);
      const off = strLen;
      const bytes = new TextEncoder().encode(s);
      strChunks.push(bytes, new Uint8Array([0]));
      strLen += bytes.length + 1;
      strMap.set(s, off);
      return off;
    }

    const listTable = [];
    const branchTable = [];
    const paramTable = [];
    const idxOf = (n) => (n ? n.idx : -1);

    const nodeMeta = nodes.map((n) => {
      const m = { list_off: -1, list_count: 0, branch_off: -1, branch_count: 0, param_off: -1, param_count: 0 };
      if (n.list) {
        m.list_off = listTable.length;
        m.list_count = n.list.length;
        for (const item of n.list) listTable.push(idxOf(item));
      }
      if (n.branches) {
        m.branch_off = branchTable.length;
        m.branch_count = n.branches.length;
        for (const br of n.branches) branchTable.push([idxOf(br.cond), idxOf(br.block)]);
      }
      if (n.params) {
        m.param_off = paramTable.length;
        m.param_count = n.params.length;
        for (const p of n.params) paramTable.push(internStr(p));
      }
      return m;
    });

    const strValOff = nodes.map((n) => internStr(n.str_val));
    const nameOff = nodes.map((n) => internStr(n.name));

    const HEADER = 27, NODE = 36;
    const total = HEADER + nodes.length * NODE + listTable.length * 4
                + branchTable.length * 8 + paramTable.length * 4 + strLen;
    const buf = new ArrayBuffer(total);
    const dv = new DataView(buf);
    const bytes = new Uint8Array(buf);
    let off = 0;

    // Header: "MAS2", version 2
    bytes.set([0x4d, 0x41, 0x53, 0x32], off); off += 4;
    dv.setUint8(off, 2); off += 1;
    dv.setUint16(off, nodes.length, true); off += 2;
    dv.setUint32(off, listTable.length, true); off += 4;
    dv.setUint32(off, branchTable.length, true); off += 4;
    dv.setUint32(off, paramTable.length, true); off += 4;
    dv.setUint32(off, strLen, true); off += 4;
    dv.setInt32(off, rootIdx, true); off += 4;

    // Compact 36-byte MAS2 node records
    for (let i = 0; i < nodes.length; i++) {
      const n = nodes[i], m = nodeMeta[i];
      const r = off;
      dv.setUint8(r + 0, n.kind);
      dv.setUint8(r + 1, n.op === null ? 0 : n.op);
      dv.setUint8(r + 2, n.bool_val ? 1 : 0);
      dv.setUint8(r + 3, m.param_count);
      dv.setUint16(r + 4, n.line & 0xffff, true);
      dv.setUint16(r + 6, m.list_count, true);
      if (n.kind === KIND.LITERAL_FLOAT) dv.setFloat32(r + 8, n.float_val || 0, true);
      else dv.setInt32(r + 8, (n.int_val | 0), true);
      dv.setInt32(r + 12, strValOff[i], true);
      dv.setInt32(r + 16, nameOff[i], true);
      dv.setInt16(r + 20, idxOf(n.a), true);
      dv.setInt16(r + 22, idxOf(n.b), true);
      dv.setInt16(r + 24, idxOf(n.c), true);
      dv.setUint16(r + 26, m.branch_count, true);
      dv.setInt32(r + 28, m.list_off, true);
      dv.setInt16(r + 32, m.branch_off, true);
      dv.setInt16(r + 34, m.param_off, true);
      off += NODE;
    }

    for (const idx of listTable) { dv.setInt32(off, idx, true); off += 4; }
    for (const [c, b] of branchTable) { dv.setInt32(off, c, true); dv.setInt32(off + 4, b, true); off += 8; }
    for (const s of paramTable) { dv.setInt32(off, s, true); off += 4; }
    for (const chunk of strChunks) { bytes.set(chunk, off); off += chunk.length; }
    return buf;
  }

  function arrayBufferToBase64(buf) {
    const bytes = new Uint8Array(buf);
    let binary = '';
    const chunk = 0x8000;
    for (let i = 0; i < bytes.length; i += chunk) {
      binary += String.fromCharCode.apply(null, bytes.subarray(i, i + chunk));
    }
    return btoa(binary);
  }

  function compileBinary(src) {
    const tokens = lex(src);
    const { root, nodes } = parse(tokens);
    return serialize(nodes, root.idx);
  }

  function compile(src) {
    return arrayBufferToBase64(compileBinary(src));
  }

  const MedoCompiler = { compile, compileBinary, lex, parse, serialize, arrayBufferToBase64, KIND, OP };
  if (typeof module !== 'undefined' && module.exports) module.exports = MedoCompiler;
  else root.MedoCompiler = MedoCompiler;
})(typeof window !== 'undefined' ? window : globalThis);
