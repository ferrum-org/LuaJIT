/*
** String library.
** Copyright (C) 2005-2026 Mike Pall. See Copyright Notice in luajit.h
**
** Major portions taken verbatim or adapted from the Lua interpreter.
** Copyright (C) 1994-2008 Lua.org, PUC-Rio. See Copyright Notice in lua.h
*/

#define lib_string_c
#define LUA_LIB

#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"

#include "lj_obj.h"
#include "lj_gc.h"
#include "lj_err.h"
#include "lj_buf.h"
#include "lj_str.h"
#include "lj_tab.h"
#include "lj_meta.h"
#include "lj_state.h"
#include "lj_ff.h"
#include "lj_bcdump.h"
#include "lj_char.h"
#include "lj_strfmt.h"
#include "lj_lib.h"
#include "lj_udata.h"

#include <stdlib.h>
#include <stdio.h>

/* ------------------------------------------------------------------------ */

#define LJLIB_MODULE_string

LJLIB_LUA(string_len) /*
  function(s)
    CHECK_str(s)
    return #s
  end
*/

/* XRAY: Go's int arithmetic wraps. */
#define GOADD(a, b)	((int64_t)((uint64_t)(a) + (uint64_t)(b)))

/* XRAY: gopher-lua strByte (the VM handles a string of at most 1 byte). */
LJLIB_ASM(string_byte)		LJLIB_REC(string_range 0)
{
  GCstr *s = lj_lib_checkstr(L, 1);
  int64_t len = (int64_t)s->len;
  int64_t start = GOADD(lj_lib_optgoint(L, 2, 1), -1);
  int64_t end = lj_lib_optgoint(L, 3, -1);
  const unsigned char *p = (const unsigned char *)strdata(s);
  int32_t n, i;
  if (start < 0) start = GOADD(GOADD(len, start), 1);
  if (end < 0) end = GOADD(GOADD(len, end), 1);
  if (L->top - L->base == 2) {
    if (start < 0 || start >= len) return FFH_RES(0);
    setintV(L->base-1-LJ_FR2, p[start]);
    return FFH_RES(1);
  }
  if (start < 0) start = 0;
  if (end > len) end = len;
  if (end < 0 || end <= start || start >= len) return FFH_RES(0);
  n = (int32_t)(end - start);
  lj_lib_goreserve(L, n);
  for (i = 0; i < n; i++)
    setintV(L->base + i-1-LJ_FR2, p[start+i]);
  return FFH_RES(n);
}

/* XRAY: gopher-lua strChar: each number's low byte. */
LJLIB_ASM(string_char)		LJLIB_REC(.)
{
  int i, nargs = (int)(L->top - L->base);
  char *buf = lj_buf_tmp(L, (MSize)nargs);
  for (i = 1; i <= nargs; i++)
    buf[i-1] = (char)(uint8_t)lj_lib_checkgoint(L, i);
  setstrV(L, L->base-1-LJ_FR2, lj_str_new(L, buf, (size_t)nargs));
  return FFH_RES(1);
}

/* XRAY: gopher-lua luaIndex2StringIndex. */
static int64_t str_goindex(int64_t len, int64_t i, int start)
{
  if (start && i != 0) i = GOADD(i, -1);
  if (i < 0) i = GOADD(GOADD(len, i), 1);
  if (i < 0) i = 0;
  if (!start && i > len) i = len;
  return i;
}

/* XRAY: gopher-lua strSub (the VM handles int32 positions). */
LJLIB_ASM(string_sub)		LJLIB_REC(string_range 1)
{
  GCstr *s = lj_lib_checkstr(L, 1);
  int64_t len = (int64_t)s->len;
  int64_t start = str_goindex(len, lj_lib_checkgoint(L, 2), 1);
  int64_t end = str_goindex(len, lj_lib_optgoint(L, 3, -1), 0);
  GCstr *r = &G(L)->strempty;
  if (start < len && end >= start)
    r = lj_str_new(L, strdata(s) + start, (size_t)(end - start));
  setstrV(L, L->base-1-LJ_FR2, r);
  return FFH_RES(1);
}

/* XRAY: gopher-lua strRep: no separator. */
LJLIB_CF(string_rep)		LJLIB_REC(.)
{
  GCstr *s = lj_lib_checkstr(L, 1);
  int64_t rep = lj_lib_checkgoint(L, 2);
  SBuf *sb = lj_buf_tmp_(L);
  if (rep > 0 && s->len && (uint64_t)rep > 0x7fffffffu / s->len)
    lj_lib_goerror(L, "not enough memory");
  sb = lj_buf_putstr_rep(sb, s, rep < 0 ? 0 : (int32_t)rep);
  setstrV(L, L->top-1, lj_buf_str(L, sb));
  lj_gc_check(L);
  return 1;
}

LJLIB_ASM(string_reverse)  LJLIB_REC(string_op IRCALL_lj_buf_putstr_reverse)
{
  lj_lib_checkstr(L, 1);
  return FFH_RETRY;
}
LJLIB_ASM_(string_lower)  LJLIB_REC(string_op IRCALL_lj_buf_putstr_lower)
LJLIB_ASM_(string_upper)  LJLIB_REC(string_op IRCALL_lj_buf_putstr_upper)

/* ------------------------------------------------------------------------ */

static int writer_buf(lua_State *L, const void *p, size_t size, void *sb)
{
  lj_buf_putmem((SBuf *)sb, p, (MSize)size);
  UNUSED(L);
  return 0;
}

LJLIB_CF(string_dump)
{
  GCproto *pt = lj_lib_checkLproto(L, 1, 1);
  uint32_t flags = 0;
  SBuf *sb;
  TValue *o = L->base+1;
  if (o < L->top) {
    if (tvisstr(o)) {
      const char *mode = strVdata(o);
      char c;
      while ((c = *mode++)) {
	if (c == 's') flags |= BCDUMP_F_STRIP;
	if (c == 'd') flags |= BCDUMP_F_DETERMINISTIC;
      }
    } else if (tvistruecond(o)) {
      flags |= BCDUMP_F_STRIP;
    }
  }
  sb = lj_buf_tmp_(L);  /* Assumes lj_bcwrite() doesn't use tmpbuf. */
  L->top = L->base+1;
  if (!pt || lj_bcwrite(L, pt, writer_buf, sb, flags))
    lj_err_caller(L, LJ_ERR_STRDUMP);
  setstrV(L, L->top-1, lj_buf_str(L, sb));
  lj_gc_check(L);
  return 1;
}

/* ------------------------------------------------------------------------ */

/* XRAY: gopher-lua's pattern matching (pm/pm.go) and its find, match,
** gmatch and gsub (stringlib.go): a pattern compiles to instructions a
** backtracking machine runs; results, errors and quirks are gopher-lua's.
*/

#if defined(_MSC_VER)
#define GOPM_TLS	__declspec(thread)
#else
#define GOPM_TLS	__thread
#endif

#define GOPM_EOS	(-1)
#define GOPM_UNKNOWN	(-2)
#define GOPM_MAXREC	1000000

enum {
  GOPM_CHAR, GOPM_MATCH, GOPM_TAILMATCH, GOPM_JMP, GOPM_SPLIT, GOPM_SAVE,
  GOPM_PSAVE, GOPM_BRACE, GOPM_NUMBER,
  GOPM_STAR, GOPM_PLUS  /* A greedy "c*" (SPLIT) or "c+" (CHAR) loop. */
};

typedef struct GoInst {
  int32_t op, a, b;  /* CHAR: a = class; JMP/SPLIT: targets; SAVE: slot. */
} GoInst;

typedef struct GoProg {
  int32_t ninst, mushead;
  int32_t first;  /* The class every match starts with, or -1. */
  GoInst *inst;
  uint64_t (*cls)[4];  /* One 256-bit byte set per CHAR. */
} GoProg;

/* A growable array in malloc'd memory, kept per thread. */
typedef struct GoVec {
  void *p;
  size_t n, cap;
} GoVec;

static void *gopm_grow_(GoVec *v, size_t elt, size_t n)
{
  if (v->n + n > v->cap) {
    size_t cap = v->cap ? v->cap * 2 : 64;
    void *p;
    while (cap < v->n + n) cap *= 2;
    p = realloc(v->p, cap * elt);
    if (!p) abort();
    v->p = p;
    v->cap = cap;
  }
  v->n += n;
  return (char *)v->p + (v->n - n) * elt;
}

static LJ_AINLINE void *gopm_grow(GoVec *v, size_t elt, size_t n)
{
  if (LJ_LIKELY(v->n + n <= v->cap)) {
    v->n += n;
    return (char *)v->p + (v->n - n) * elt;
  }
  return gopm_grow_(v, elt, n);
}

/* A pattern error: the message and position, raised once memory is safe. */
typedef struct GoErr {
  const char *msg;
  int64_t pos;
} GoErr;

/* -- Parser (pm.scanner, parsePattern) and compiler ---------------------- */

typedef struct GoScan {
  const uint8_t *src;
  int64_t len, pos, spos;
  int started, sstarted;
} GoScan;

static int64_t gosc_nextpos(GoScan *sc)
{
  if (sc->pos == GOPM_EOS || sc->pos >= sc->len - 1) return GOPM_EOS;
  if (!sc->started) return 0;
  return sc->pos + 1;
}

static int64_t gosc_next(GoScan *sc)
{
  if (!sc->started) {
    sc->started = 1;
    if (sc->len == 0) sc->pos = GOPM_EOS;
  } else {
    sc->pos = gosc_nextpos(sc);
  }
  return sc->pos == GOPM_EOS ? GOPM_EOS : (int64_t)sc->src[sc->pos];
}

static int64_t gosc_peek(GoScan *sc)
{
  int ateos = sc->pos == GOPM_EOS;
  int64_t ch = gosc_next(sc);
  if (!ateos) {
    if (sc->pos == GOPM_EOS) {
      sc->pos = sc->len - 1;
    } else {
      sc->pos--;
      if (sc->pos < 0) {
	sc->pos = 0;
	sc->started = 0;
      }
    }
  }
  return ch;
}

/* singleClass.Matches. */
static int gopm_single(int64_t cls, int ch)
{
  int m;
#define GOIN(lo, hi)	(ch >= (lo) && ch <= (hi))
  if (cls < 0 || cls > 255) return 0;
  switch (cls | 0x20) {
  case 'a': m = GOIN('A', 'Z') || GOIN('a', 'z'); break;
  case 'c': m = GOIN(0x00, 0x1f) || ch == 0x7f; break;
  case 'd': m = GOIN('0', '9'); break;
  case 'l': m = GOIN('a', 'z'); break;
  case 'p': m = GOIN(0x21, 0x2f) || GOIN(0x3a, 0x40) || GOIN(0x5b, 0x60) ||
		GOIN(0x7b, 0x7e); break;
  case 's': m = ch == 0x20 || ch == 0x0c || ch == 0x0a || ch == 0x0d ||
		ch == 0x09 || ch == 0x0b; break;
  case 'u': m = GOIN('A', 'Z'); break;
  case 'w': m = GOIN('0', '9') || GOIN('A', 'Z') || GOIN('a', 'z'); break;
  case 'x': m = GOIN('0', '9') || GOIN('a', 'f') || GOIN('A', 'F'); break;
  case 'z': m = ch == 0; break;
  default: return ch == cls;
  }
#undef GOIN
  return (cls >= 'A' && cls <= 'Z') ? !m : m;
}

#define GOSET(set, b)	((set)[(b) >> 6] |= (uint64_t)1 << ((b) & 63))

static void gopm_singleset(uint64_t set[4], int64_t cls)
{
  int b;
  for (b = 0; b < 256; b++)
    if (gopm_single(cls, b)) GOSET(set, b);
}

/* A class item of a set: a char, a %class or a range (as its bytes). */
typedef struct GoItem {
  int kind;  /* 0: none, 1: char, 2: %class, 3: range. */
  int64_t ch;
  uint64_t set[4];
} GoItem;

typedef struct GoComp {
  GoScan sc;
  GoVec inst, cls;
  int32_t capture;
  GoErr err;
} GoComp;

static int gopm_fail(GoComp *c, int64_t pos, const char *msg)
{
  c->err.pos = pos;
  c->err.msg = msg;
  return -1;
}

/* parseClass(sc, allowSet=false) inside a set. */
static int gopm_item(GoComp *c, GoItem *it)
{
  int64_t ch = gosc_next(&c->sc);
  memset(it, 0, sizeof(*it));
  if (ch == '%') {
    it->kind = 2;
    gopm_singleset(it->set, gosc_next(&c->sc));
  } else if (ch == GOPM_EOS) {
    return gopm_fail(c, c->sc.pos, "unexpected EOS");
  } else {
    it->kind = 1;
    it->ch = ch;
    GOSET(it->set, ch);
  }
  return 0;
}

/* parseClassSet. */
static int gopm_classset(GoComp *c, uint64_t set[4])
{
  int not = 0, israng = 0, any = 0, i;
  GoItem last, it;
  memset(&last, 0, sizeof(last));
  memset(set, 0, 4 * sizeof(uint64_t));
  if (gosc_peek(&c->sc) == '^') {
    not = 1;
    gosc_next(&c->sc);
  }
  for (;;) {
    int64_t ch = gosc_peek(&c->sc);
    if (ch == GOPM_EOS) return gopm_fail(c, c->sc.pos, "unexpected EOS");
    if (ch == ']' && any) {
      gosc_next(&c->sc);
      break;
    }
    if ((ch == ']' || ch == '-') && any) {
      gosc_next(&c->sc);
      israng = 1;
      continue;
    }
    if (gopm_item(c, &it)) return -1;
    any = 1;
    if (israng) {  /* rangeClass of the last two: chars only. */
      GoItem r;
      memset(&r, 0, sizeof(r));
      r.kind = 3;
      if (last.kind == 1 && it.kind == 1) {
	int64_t b;
	for (b = last.ch < 0 ? 0 : last.ch; b <= it.ch && b < 256; b++)
	  GOSET(r.set, b);
      }
      last = r;
      israng = 0;
    } else {
      for (i = 0; i < 4; i++) set[i] |= last.set[i];
      last = it;
    }
  }
  for (i = 0; i < 4; i++) set[i] |= last.set[i];
  if (israng) GOSET(set, '-');
  if (not) for (i = 0; i < 4; i++) set[i] = ~set[i];
  return 0;
}

static GoInst *gopm_emit(GoComp *c, int32_t op, int32_t a, int32_t b)
{
  GoInst *in = (GoInst *)gopm_grow(&c->inst, sizeof(GoInst), 1);
  in->op = op; in->a = a; in->b = b;
  return in;
}

/* parseClass(sc, allowSet=true) as a CHAR instruction. */
static int gopm_class(GoComp *c)
{
  int64_t ch = gosc_next(&c->sc);
  uint64_t *set = (uint64_t *)gopm_grow(&c->cls, 4 * sizeof(uint64_t), 1);
  int32_t idx = (int32_t)(c->cls.n - 1);
  memset(set, 0, 4 * sizeof(uint64_t));
  if (ch == '%') {
    gopm_singleset(set, gosc_next(&c->sc));
  } else if (ch == '.') {
    set[0] = set[1] = set[2] = set[3] = ~(uint64_t)0;
  } else if (ch == '[') {
    if (gopm_classset(c, set)) return -1;
    set = (uint64_t *)c->cls.p + 4 * idx;  /* Unchanged: no growth. */
  } else if (ch == GOPM_EOS) {
    return gopm_fail(c, c->sc.pos, "unexpected EOS");
  } else {
    GOSET(set, ch);
  }
  gopm_emit(c, GOPM_CHAR, idx, 0);
  return 0;
}

/* parsePattern, compiled as it is read: a repetition rewrites the CHAR
** of the pattern's last single class.
*/
static int gopm_pattern(GoComp *c, int toplevel, int *musthead, int *musttail)
{
  int32_t single = -1;  /* Index of the last pattern's CHAR, if single. */
  if (toplevel && gosc_peek(&c->sc) == '^') {
    gosc_next(&c->sc);
    *musthead = 1;
  }
  for (;;) {
    int64_t ch = gosc_peek(&c->sc);
    int32_t at = (int32_t)c->inst.n;
    switch (ch) {
    case '%': {
      int64_t spos = c->sc.pos;
      int sstarted = c->sc.started;
      int64_t nx;
      gosc_next(&c->sc);
      nx = gosc_peek(&c->sc);
      if (nx == '0') return gopm_fail(c, c->sc.pos, "invalid capture index");
      if (nx >= '1' && nx <= '9') {
	gopm_emit(c, GOPM_NUMBER, (int32_t)(gosc_next(&c->sc) - '0'), 0);
	single = -1;
      } else if (nx == 'b') {
	int64_t b, e;
	gosc_next(&c->sc);
	b = gosc_next(&c->sc);
	e = gosc_next(&c->sc);
	gopm_emit(c, GOPM_BRACE, (int32_t)b, (int32_t)e);
	single = -1;
      } else {
	c->sc.pos = spos;
	c->sc.started = sstarted;
	if (gopm_class(c)) return -1;
	single = at;
      }
      break;
    }
    case '.': case '[': case ']':
      if (gopm_class(c)) return -1;
      single = at;
      break;
    case ')':
      if (toplevel) return gopm_fail(c, c->sc.pos, "invalid ')'");
      return 0;
    case '(':
      gosc_next(&c->sc);
      if (gosc_peek(&c->sc) == ')') {
	gosc_next(&c->sc);
	gopm_emit(c, GOPM_PSAVE, c->capture, 0);
	c->capture += 2;
      } else {
	int32_t c0 = c->capture;
	c->capture += 2;
	gopm_emit(c, GOPM_SAVE, c0, 0);
	if (gopm_pattern(c, 0, musthead, musttail)) return -1;
	if (gosc_peek(&c->sc) != ')')
	  return gopm_fail(c, c->sc.pos, "unfinished capture");
	gosc_next(&c->sc);
	gopm_emit(c, GOPM_SAVE, c0 + 1, 0);
      }
      single = -1;
      break;
    case '*': case '+': case '-': case '?':
      gosc_next(&c->sc);
      if (single >= 0) {
	GoInst *in = (GoInst *)c->inst.p;
	int32_t cls = in[single].a, idx = single;
	c->inst.n = (size_t)idx;
	switch (ch) {
	case '*':
	  gopm_emit(c, GOPM_STAR, cls, idx + 3);
	  gopm_emit(c, GOPM_CHAR, cls, 0);
	  gopm_emit(c, GOPM_JMP, idx, 0);
	  break;
	case '+':
	  gopm_emit(c, GOPM_PLUS, cls, idx + 2);
	  gopm_emit(c, GOPM_SPLIT, idx, idx + 2);
	  break;
	case '-':
	  gopm_emit(c, GOPM_SPLIT, idx + 3, idx + 1);
	  gopm_emit(c, GOPM_CHAR, cls, 0);
	  gopm_emit(c, GOPM_JMP, idx, 0);
	  break;
	default:
	  gopm_emit(c, GOPM_SPLIT, idx + 1, idx + 2);
	  gopm_emit(c, GOPM_CHAR, cls, 0);
	  break;
	}
	single = -1;
	break;
      }
      goto emitchar;
    case '$': {
      int64_t nx = gosc_nextpos(&c->sc);
      gosc_next(&c->sc);
      if (toplevel && (nx == c->sc.len - 1 || nx == GOPM_EOS)) {
	*musttail = 1;
	single = -1;
	break;
      }
      goto emitchar;
    }
    case GOPM_EOS:
      gosc_next(&c->sc);
      return 0;
    default:
      gosc_next(&c->sc);
    emitchar: {
      uint64_t *set = (uint64_t *)gopm_grow(&c->cls, 4 * sizeof(uint64_t), 1);
      memset(set, 0, 4 * sizeof(uint64_t));
      GOSET(set, ch);
      gopm_emit(c, GOPM_CHAR, (int32_t)(c->cls.n - 1), 0);
      single = at;
      break;
      }
    }
  }
}

/* -- The machine (recursiveVM) and pm.Find --------------------------------- */

/* A frame: a split's alternative, or a capture slot's old value. */
/* A frame: a split's alternative, a capture slot's old value, or a greedy
** loop's alternatives (continue at pc v from sp down to lo).
*/
typedef struct GoFrame {
  int32_t save;  /* Slot + 1 for a save, 0 for a split, -1 for a loop. */
  uint32_t v;  /* Split, loop: the alternative pc; save: the old value. */
  size_t sp, lo;
} GoFrame;

/* The matches of a find: slots (pos << 1, | 1 for a position capture) of
** each match one after the other; ends[i] ends match i's slots.
*/
typedef struct GoMatches {
  GoVec slots, ends;
} GoMatches;


/* The per-thread state: compiled patterns, the compiler's and the
** machine's buffers, the last matches (taken once per call: TLS is slow).
*/
#define GOPM_CACHED	32

typedef struct GoCached {
  size_t len;
  char *pat;
  GoProg *prog;
} GoCached;

typedef struct GoTls {
  GoCached cache[GOPM_CACHED];
  int ncached;
  GoComp comp;
  GoVec frames;
  GoMatches matches;
} GoTls;

static GOPM_TLS GoTls gopm_tls;

/* -- Compiled patterns, a few kept per thread ----------------------------- */


static void gopm_free(GoCached *e)
{
  free(e->pat);
  free(e->prog);
}

/* The program of a pattern, or NULL with the error in *err. */
static GoProg *gopm_program(GoTls *t, const char *pat, size_t len,
			    GoErr *err)
{
  GoComp *c = &t->comp;
  GoCached *gopm_cache = t->cache;
  int i, musthead = 0, musttail = 0;
  GoProg *prog;
  size_t isz, csz;
  for (i = 0; i < t->ncached; i++)
    if (gopm_cache[i].len == len && !memcmp(gopm_cache[i].pat, pat, len))
      return gopm_cache[i].prog;
  c->sc.src = (const uint8_t *)pat;
  c->sc.len = (int64_t)len;
  c->sc.pos = 0;
  c->sc.started = 0;
  c->inst.n = c->cls.n = 0;
  c->capture = 2;
  gopm_emit(c, GOPM_SAVE, 0, 0);
  if (gopm_pattern(c, 1, &musthead, &musttail)) {
    *err = c->err;
    return NULL;
  }
  if (musttail) {
    gopm_emit(c, GOPM_SAVE, 1, 0);
    gopm_emit(c, GOPM_TAILMATCH, 0, 0);
  }
  gopm_emit(c, GOPM_SAVE, 1, 0);
  gopm_emit(c, GOPM_MATCH, 0, 0);
  isz = c->inst.n * sizeof(GoInst);
  csz = c->cls.n * 4 * sizeof(uint64_t);
  prog = (GoProg *)malloc(sizeof(GoProg) + csz + isz);
  if (!prog) abort();
  prog->cls = (uint64_t (*)[4])(prog + 1);
  prog->inst = (GoInst *)((char *)(prog + 1) + csz);
  if (csz) memcpy(prog->cls, c->cls.p, csz);
  memcpy(prog->inst, c->inst.p, isz);
  prog->ninst = (int32_t)c->inst.n;
  prog->mushead = musthead;
  for (i = 1; prog->inst[i].op == GOPM_SAVE || prog->inst[i].op == GOPM_PSAVE;)
    i++;
  prog->first = (prog->inst[i].op == GOPM_CHAR ||
		 prog->inst[i].op == GOPM_PLUS) ? prog->inst[i].a : -1;
  if (t->ncached == GOPM_CACHED) {
    gopm_free(&gopm_cache[0]);
    memmove(gopm_cache, gopm_cache + 1, (GOPM_CACHED-1) * sizeof(GoCached));
    t->ncached--;
  }
  gopm_cache[t->ncached].len = len;
  gopm_cache[t->ncached].pat = (char *)malloc(len ? len : 1);
  if (!gopm_cache[t->ncached].pat) abort();
  memcpy(gopm_cache[t->ncached].pat, pat, len);
  gopm_cache[t->ncached].prog = prog;
  t->ncached++;
  return prog;
}

/* Grows the current match's slots (from base) to len, zero-filled. */
static LJ_AINLINE uint32_t *gopm_slots(GoVec *v, size_t base, size_t len)
{
  if (v->n - base < len) {
    size_t old = v->n;
    size_t i;
    gopm_grow(v, sizeof(uint32_t), base + len - old);
    for (i = old; i < base + len; i++) ((uint32_t *)v->p)[i] = 0;
  }
  return (uint32_t *)v->p + base;
}

#define GOFRAME(f, s, val, at) \
  do { \
    GoFrame *f_ = (GoFrame *)gopm_grow(frames, sizeof(GoFrame), 1); \
    f_->save = (s); f_->v = (val); f_->sp = (at); \
    if (++depth + 1 > GOPM_MAXREC) goto toocomplex; \
  } while (0)

/* The frames a greedy loop pushes, one per char it matched: k + extra
** (counted the way the machine counts), all but the last kept.
*/
#define GOLOOP(lo_, hi_, cont, k, extra) \
  do { \
    if (depth + (k) + (extra) + 1 > GOPM_MAXREC) goto toocomplex; \
    if ((hi_) > (lo_)) { \
      GoFrame *f_ = (GoFrame *)gopm_grow(frames, sizeof(GoFrame), 1); \
      f_->save = -1; f_->v = (uint32_t)(cont); f_->lo = (lo_); \
      f_->sp = (hi_) - 1; \
    } \
    depth += (k) + (extra) - 1; \
  } while (0)

/* Runs the program from sp: the match's end, -1 for none, -2 on error. */
static int64_t gopm_run(GoProg *prog, const uint8_t *src, size_t len,
			size_t sp, GoVec *sv, size_t base, GoVec *frames,
			GoErr *err)
{
  int32_t pc = 1;
  size_t depth = 1;  /* The machine's frames (a loop frame holds many). */
  frames->n = 0;
  /* SAVE 0 first: its frame would only restore a slot a failure drops. */
  gopm_slots(sv, base, 1)[0] = (uint32_t)sp << 1;
  for (;;) {
    GoInst *in = &prog->inst[pc];
    switch (in->op) {
    case GOPM_STAR: case GOPM_PLUS: {
      const uint64_t *set = prog->cls[in->a];
      size_t e = sp;
      while (e < len && ((set[src[e] >> 6] >> (src[e] & 63)) & 1)) e++;
      if (in->op == GOPM_STAR) {  /* Frames at sp .. e, e popped. */
	GOLOOP(sp, e, in->b, e - sp, 1);
      } else {  /* Frames at sp+1 .. e, e popped. */
	if (e == sp) break;
	GOLOOP(sp + 1, e, in->b, e - sp, 0);
      }
      pc = in->b;
      sp = e;
      continue;
    }
    case GOPM_CHAR: {
      if (sp < len) {
	uint8_t b = src[sp];
	if ((prog->cls[in->a][b >> 6] >> (b & 63)) & 1) {
	  pc++; sp++;
	  continue;
	}
      }
      break;
    }
    case GOPM_MATCH:
      return (int64_t)sp;
    case GOPM_TAILMATCH:
      if (sp >= len) return (int64_t)sp;
      break;
    case GOPM_JMP:
      pc = in->a;
      continue;
    case GOPM_SPLIT:
      GOFRAME(f, 0, (uint32_t)in->b, sp);
      pc = in->a;
      continue;
    case GOPM_SAVE: {
      uint32_t *s = gopm_slots(sv, base, (size_t)in->a + 1);
      uint32_t old = s[in->a];
      s[in->a] = (uint32_t)sp << 1;
      GOFRAME(f, in->a + 1, old, 0);
      pc++;
      continue;
    }
    case GOPM_PSAVE: {
      uint32_t *s = gopm_slots(sv, base, (size_t)in->a + 2);
      s[in->a] = s[in->a + 1] = (uint32_t)(sp + 1) << 1 | 1;
      pc++;
      continue;
    }
    case GOPM_BRACE:
      if (sp < len && src[sp] == (uint32_t)in->a) {
	int32_t count = 1;
	int found = 0;
	sp++;
	while (sp < len) {
	  if (src[sp] == (uint32_t)in->b) count--;
	  if (count == 0) {
	    found = 1;
	    break;
	  }
	  if (src[sp] == (uint32_t)in->a) count++;
	  sp++;
	}
	if (found) {
	  pc++; sp++;
	  continue;
	}
      }
      break;
    case GOPM_NUMBER: {
      size_t idx = (size_t)in->a * 2, n = sv->n - base;
      uint32_t *s = (uint32_t *)sv->p + base;
      size_t cs, ce;
      if (idx + 1 >= n) {
	err->msg = "invalid capture index";
	err->pos = GOPM_UNKNOWN;
	return -2;
      }
      cs = s[idx] >> 1;
      ce = s[idx + 1] >> 1;
      if (ce < cs) ce = cs;
      if (len - (sp < len ? sp : len) >= ce - cs &&
	  !memcmp(src + sp, src + cs, ce - cs)) {
	pc++;
	sp += ce - cs;
	continue;
      }
      break;
    }
    }
    /* A sub-run failed: resume the closest split, undoing saves. */
    for (;;) {
      GoFrame *f;
      if (frames->n == 0) return -1;  /* (The SAVE 0 frame is left.) */
      f = (GoFrame *)frames->p + (frames->n - 1);
      depth--;
      if (f->save == -1) {
	pc = (int32_t)f->v;
	sp = f->sp;
	if (f->sp == f->lo) frames->n--; else f->sp--;
	break;
      }
      frames->n--;
      if (f->save) {
	((uint32_t *)sv->p)[base + f->save - 1] = f->v;
      } else {
	pc = (int32_t)f->v;
	sp = f->sp;
	break;
      }
    }
  }
toocomplex:
  err->msg = "pattern/input too complex";
  err->pos = GOPM_UNKNOWN;
  return -2;
}

/* pm.Find: up to limit matches (negative: all) from offset. */
static int gopm_find(GoProg *prog, const uint8_t *src, size_t len,
		     size_t offset, int64_t limit, GoMatches *m, GoVec *frames,
		     GoErr *err)
{
  size_t sp = offset;
  m->slots.n = m->ends.n = 0;
  while (sp <= len) {
    size_t base = m->slots.n;
    int64_t end;
    if (prog->first >= 0 && !prog->mushead && limit != 0) {
      /* A start not in the first class fails at once: skip it (limit 0
      ** stops after the first try).
      */
      const uint64_t *set = prog->cls[prog->first];
      while (sp < len && !((set[src[sp] >> 6] >> (src[sp] & 63)) & 1)) sp++;
      if (sp == len) break;
    }
    end = gopm_run(prog, src, len, sp, &m->slots, base, frames, err);
    if (end == -2) return -1;
    sp++;
    if (end >= 0) {
      if ((size_t)end > sp) sp = (size_t)end;
      *(size_t *)gopm_grow(&m->ends, sizeof(size_t), 1) = m->slots.n;
    } else {
      m->slots.n = base;
    }
    if ((int64_t)m->ends.n == limit || prog->mushead) break;
  }
  return 0;
}

/* -- The library functions ------------------------------------------------ */

/* Raises a pattern error like gopher-lua's RaiseError(err.Error()). */
static LJ_NORET void gopm_raise(lua_State *L, GoErr *err)
{
  if (err->pos == GOPM_EOS)
    lj_strfmt_pushf(L, "%s at EOS", err->msg);
  else if (err->pos == GOPM_UNKNOWN)
    lj_strfmt_pushf(L, "%s", err->msg);
  else
    lj_strfmt_pushf(L, "%s at %d", err->msg, (int32_t)err->pos);
  luaL_where(L, 1);
  lua_insert(L, -2);
  lua_concat(L, 2);
  lj_err_run(L);
}

/* A Go runtime panic: its message alone. */
static LJ_NORET void gopm_panic(lua_State *L, const char *msg)
{
  lua_pushstring(L, msg);
  lj_err_run(L);
}

/* The matches of pattern p in s (from offset), in the thread's buffers. */
static GoMatches *gopm_matchesof(lua_State *L, GCstr *s, GCstr *p,
				 size_t offset, int64_t limit)
{
  GoTls *t = &gopm_tls;
  GoErr err;
  GoProg *prog = gopm_program(t, strdata(p), p->len, &err);
  if (!prog || gopm_find(prog, (const uint8_t *)strdata(s), s->len, offset,
			 limit, &t->matches, &t->frames, &err))
    gopm_raise(L, &err);
  return &t->matches;
}

#define GOM_SLOTS(m, i) \
  ((uint32_t *)(m)->slots.p + ((i) ? ((size_t *)(m)->ends.p)[(i)-1] : 0))
#define GOM_LEN(m, i) \
  (((size_t *)(m)->ends.p)[i] - ((i) ? ((size_t *)(m)->ends.p)[(i)-1] : 0))
#define GOS_ISPOS(s, i)	((s)[i] & 1)
#define GOS_GET(s, i)	((size_t)((s)[i] >> 1))

/* Capture i (a slot pair) of a match as a string. */
static void gopm_pushcap(lua_State *L, const char *src, size_t len,
			 const uint32_t *s, size_t i)
{
  size_t a = GOS_GET(s, i), b = GOS_GET(s, i+1);
  if (b < a) b = a;
  if (b > len) a = b = 0;
  setstrV(L, L->top++, lj_str_new(L, src + a, b - a));
}

/* Pushes the captures from slot `from` (positions as numbers). */
static void gopm_pushcaps(lua_State *L, const char *src, size_t len,
			  const uint32_t *s, size_t n, size_t from)
{
  size_t i;
  if (n / 2 + 2 > LUA_MINSTACK) lj_lib_goreserve(L, (int64_t)(n / 2));
  for (i = from; i < n; i += 2) {
    if (GOS_ISPOS(s, i)) setnumV(L->top++, (lua_Number)GOS_GET(s, i));
    else gopm_pushcap(L, src, len, s, i);
  }
}

/* A pattern without gopher-lua's special characters matches itself. */
static LJ_AINLINE int gopm_literal(const char *q, MSize len)
{
  static const uint32_t special[8] = {  /* $ ( ) * + - . % ? [ ^ */
    0, 0x80006f30u, 0x48000000u, 0, 0, 0, 0, 0
  };
  MSize i;
  for (i = 0; i < len; i++) {
    uint8_t c = (uint8_t)q[i];
    if ((special[c >> 5] >> (c & 31)) & 1) return 0;
  }
  return 1;
}

LJLIB_CF(string_find)		LJLIB_REC(.)
{
  GCstr *s = lj_lib_checkstr(L, 1), *p = lj_lib_checkstr(L, 2);
  int64_t init;
  int plain;
  if (p->len == 0) {
    setnumV(L->top++, 1);
    setnumV(L->top++, 0);
    return 2;
  }
  init = str_goindex((int64_t)s->len, lj_lib_optgoint(L, 3, 1), 1);
  plain = L->top - L->base == 4 && tvistruecond(L->base+3);
  if (!plain && strdata(p)[0] == '^' && gopm_literal(strdata(p)+1, p->len-1)) {
    MSize n = p->len - 1;  /* An anchored literal matches at init only. */
    if (init <= (int64_t)s->len && s->len - (MSize)init >= n &&
	!memcmp(strdata(s) + init, strdata(p) + 1, n)) {
      setnumV(L->top++, (lua_Number)(init + 1));
      setnumV(L->top++, (lua_Number)(init + n));
      return 2;
    }
    setnilV(L->top++);
    return 1;
  }
  if (plain || gopm_literal(strdata(p), p->len)) {
    const char *q;
    if (init > (int64_t)s->len) {
      if (plain) {  /* Go's panic for str[init:]. */
	char buf[96];
	sprintf(buf, "runtime error: slice bounds out of range [%lld:%u]",
		(long long)init, (unsigned)s->len);
	gopm_panic(L, buf);
      }
      setnilV(L->top++);
      return 1;
    }
    q = lj_str_find(strdata(s) + init, strdata(p), s->len - (MSize)init,
		    p->len);
    if (!q) {
      setnilV(L->top++);
      return 1;
    }
    setnumV(L->top++, (lua_Number)(q - strdata(s) + 1));
    setnumV(L->top++, (lua_Number)(q - strdata(s) + p->len));
    return 2;
  } else {
    GoMatches *m = gopm_matchesof(L, s, p, (size_t)init, 1);
    const uint32_t *sl;
    size_t n;
    if (m->ends.n == 0) {
      setnilV(L->top++);
      return 1;
    }
    sl = GOM_SLOTS(m, 0);
    n = GOM_LEN(m, 0);
    setnumV(L->top++, (lua_Number)(GOS_GET(sl, 0) + 1));
    setnumV(L->top++, (lua_Number)GOS_GET(sl, 1));
    gopm_pushcaps(L, strdata(s), s->len, sl, n, 2);
    return (int)(n / 2 + 1);
  }
}

/* No match pushes nil but returns nothing (like gopher-lua). */
LJLIB_CF(string_match)
{
  GCstr *s = lj_lib_checkstr(L, 1), *p = lj_lib_checkstr(L, 2);
  int64_t offset = lj_lib_optgoint(L, 3, 1), len = (int64_t)s->len;
  GoMatches *m;
  const uint32_t *sl;
  size_t n;
  if (offset < 0) offset = GOADD(GOADD(len, offset), 1);
  offset = GOADD(offset, -1);
  if (offset < 0) offset = 0;
  if (p->len && strdata(p)[0] == '^' && gopm_literal(strdata(p)+1, p->len-1)) {
    MSize n = p->len - 1;  /* An anchored literal matches at offset only. */
    if (offset <= len && (MSize)(len - offset) >= n &&
	!memcmp(strdata(s) + offset, strdata(p) + 1, n)) {
      lua_pushlstring(L, strdata(p) + 1, n);
      return 1;
    }
    setnilV(L->top++);
    return 0;
  }
  if (p->len && gopm_literal(strdata(p), p->len)) {
    if (offset <= len && lj_str_find(strdata(s) + offset, strdata(p),
				     (MSize)(len - offset), p->len)) {
      copyTV(L, L->top++, L->base+1);
      return 1;
    }
    setnilV(L->top++);
    return 0;
  }
  m = gopm_matchesof(L, s, p, (size_t)offset, 1);
  if (m->ends.n == 0) {
    setnilV(L->top++);
    return 0;
  }
  sl = GOM_SLOTS(m, 0);
  n = GOM_LEN(m, 0);
  if (n == 2) {
    gopm_pushcap(L, strdata(s), s->len, sl, 0);
    return 1;
  }
  gopm_pushcaps(L, strdata(s), s->len, sl, n, 2);
  return (int)(n / 2 - 1);
}

/* gmatch's state: the subject and every match's captures up front. */
typedef struct GoGmatch {
  GCRef str;
  uint32_t next, n;
  uint32_t ends[1];  /* n ends of the slots that follow them. */
} GoGmatch;

#define GOGM_SLOTS(g)	((g)->ends + (g)->n)

LJLIB_NOREG LJLIB_CF(string_gmatch_aux)
{
  TValue *o = L->base;
  GoGmatch *g;
  GCstr *str;
  uint32_t idx, *sl, n;
  if (!(o < L->top && tvisudata(o)))
    lj_err_argt(L, 1, LUA_TUSERDATA);
  if (udataV(o)->udtype != UDTYPE_GOMATCH)
    lj_err_argt(L, 1, LUA_TUSERDATA);
  g = (GoGmatch *)uddata(udataV(o));
  idx = g->next++;
  if (idx >= g->n) {
    if (idx == g->n) return 0;
    lj_strfmt_pushf(L, "runtime error: index out of range [%d] with length %d",
		    (int32_t)idx, (int32_t)g->n);
    lj_err_run(L);
  }
  str = gco2str(gcref(g->str));
  sl = GOGM_SLOTS(g) + (idx ? g->ends[idx-1] : 0);
  n = g->ends[idx] - (idx ? g->ends[idx-1] : 0);
  if (n == 2) {
    gopm_pushcap(L, strdata(str), str->len, sl, 0);
    return 1;
  }
  gopm_pushcaps(L, strdata(str), str->len, sl, n, 2);
  return (int)(n / 2 - 1);
}

/* Returns the iterator and its state (gopher-lua's userdata). */
LJLIB_CF(string_gmatch)
{
  GCstr *s = lj_lib_checkstr(L, 1), *p = lj_lib_checkstr(L, 2);
  GoMatches *m = gopm_matchesof(L, s, p, 0, -1);
  size_t i, nm = m->ends.n, ns = m->slots.n;
  GCudata *ud;
  GoGmatch *g;
  lj_lib_pushcc(L, lj_cf_string_gmatch_aux, FF_string_gmatch_aux, 0);
  ud = lj_udata_new(L, (MSize)(sizeof(GoGmatch) + (nm + ns) * sizeof(uint32_t)),
		    tabref(curr_func(L)->c.env));
  ud->udtype = UDTYPE_GOMATCH;
  setudataV(L, L->top++, ud);
  g = (GoGmatch *)uddata(ud);
  setgcref(g->str, obj2gco(s));
  g->next = 0;
  g->n = (uint32_t)nm;
  for (i = 0; i < nm; i++) g->ends[i] = (uint32_t)((size_t *)m->ends.p)[i];
  memcpy(GOGM_SLOTS(g), m->slots.p, ns * sizeof(uint32_t));
  lj_gc_check(L);
  return 2;
}

/* capturedString(idx) appended to b. */
static void gopm_addcaptured(lua_State *L, luaL_Buffer *b, const char *src,
			     size_t len, const uint32_t *s, size_t n,
			     size_t idx)
{
  if (idx > 2 && idx >= n) lj_lib_goerror(L, "invalid capture index");
  if (idx >= n && idx == 2) idx = 0;
  if (GOS_ISPOS(s, idx)) {
    char buf[24];
    int k = sprintf(buf, "%u", (unsigned)GOS_GET(s, idx));
    luaL_addlstring(b, buf, (size_t)k);
  } else {
    size_t a = GOS_GET(s, idx), e = GOS_GET(s, idx+1);
    if (e < a) e = a;
    if (e > len) a = e = 0;
    luaL_addlstring(b, src + a, e - a);
  }
}

/* capturedString(idx) pushed. */
static void gopm_pushcaptured(lua_State *L, const char *src, size_t len,
			      const uint32_t *s, size_t n, size_t idx)
{
  if (idx > 2 && idx >= n) lj_lib_goerror(L, "invalid capture index");
  if (idx >= n && idx == 2) idx = 0;
  if (GOS_ISPOS(s, idx))
    lj_strfmt_pushf(L, "%d", (int32_t)GOS_GET(s, idx));
  else
    gopm_pushcap(L, src, len, s, idx);
}

/* strGsubStr: "%0" to "%9" are captures, "%%" is "%", other "%c" stay. */
static void gopm_addrepl(lua_State *L, luaL_Buffer *b, GCstr *repl,
			 const char *src, size_t len, const uint32_t *s,
			 size_t n)
{
  const char *r = strdata(repl);
  size_t i, rl = repl->len;
  int flag = 0;
  for (i = 0; i < rl; i++) {
    char c = r[i];
    if (c == '%' && i + 1 < rl && r[i+1] == '%') {
      flag = 0;
      luaL_addchar(b, '%');
      i++;
    } else if (c == '%' && i != rl - 1) {
      flag = 1;
    } else if (flag) {
      if (c >= '0' && c <= '9') {
	gopm_addcaptured(L, b, src, len, s, n, 2 * (size_t)(c - '0'));
      } else {
	luaL_addchar(b, '%');
	luaL_addchar(b, c);
      }
      flag = 0;
    } else {
      luaL_addchar(b, c);
    }
  }
}

LJLIB_CF(string_gsub)
{
  TValue subj = *L->base;  /* No match returns it as given. */
  GCstr *s = lj_lib_checkstr(L, 1), *p = lj_lib_checkstr(L, 2);
  int kind = lua_type(L, 3);
  int64_t limit;
  GoMatches *m;
  const uint32_t *slots;
  const size_t *ends;
  size_t i, nm, last = 0, len = s->len;
  const char *src = strdata(s);
  luaL_Buffer b;
  if (kind != LUA_TSTRING && kind != LUA_TTABLE && kind != LUA_TFUNCTION) {
    const char *t = kind == LUA_TNONE ? "nil" : lua_typename(L, kind);
    lj_strfmt_pushf(L, "string or table or function expected, got %s", t);
    luaL_argerror(L, 3, strVdata(L->top-1));
  }
  limit = lj_lib_optgoint(L, 4, -1);
  m = gopm_matchesof(L, s, p, 0, limit);
  nm = m->ends.n;
  if (nm == 0) {
    L->top = L->base+1;
    copyTV(L, L->base, &subj);
    lua_pushnumber(L, 0);
    return 2;
  }
  if (kind == LUA_TSTRING) {
    slots = (const uint32_t *)m->slots.p;
    ends = (const size_t *)m->ends.p;
  } else {  /* A replacement may match again: keep these. */
    size_t ns = m->slots.n * sizeof(uint32_t), ne = nm * sizeof(size_t);
    char *keep;
    L->top = L->base+3;
    keep = (char *)lua_newuserdata(L, ne + ns);
    memcpy(keep, m->ends.p, ne);
    memcpy(keep + ne, m->slots.p, ns);
    ends = (const size_t *)keep;
    slots = (const uint32_t *)(keep + ne);
  }
  luaL_buffinit(L, &b);
  for (i = 0; i < nm; i++) {
    const uint32_t *sl = slots + (i ? ends[i-1] : 0);
    size_t n = ends[i] - (i ? ends[i-1] : 0);
    size_t start = GOS_GET(sl, 0), end = GOS_GET(sl, 1);
    luaL_addlstring(&b, src + (last < start ? last : start),
		    start - (last < start ? last : start));
    if (kind == LUA_TSTRING) {
      gopm_addrepl(L, &b, strV(L->base+2), src, len, sl, n);
    } else {
      int ok;
      lua_checkstack(L, (int)(n / 2) + 3);
      if (kind == LUA_TTABLE) {  /* The first capture (or the match). */
	size_t idx = n > 2 ? 2 : 0;
	lua_pushvalue(L, 3);
	if (GOS_ISPOS(sl, idx)) lua_pushnumber(L, (lua_Number)GOS_GET(sl, idx));
	else gopm_pushcap(L, src, len, sl, idx);
	lua_gettable(L, -2);
	lua_remove(L, -2);
      } else {  /* The captures (or the match) as arguments. */
	int nargs = 1;
	lua_pushvalue(L, 3);
	if (n > 2) {
	  size_t k;
	  for (k = 2; k < n; k += 2) {
	    if (GOS_ISPOS(sl, k)) lua_pushnumber(L, (lua_Number)GOS_GET(sl, k));
	    else gopm_pushcaptured(L, src, len, sl, n, k);
	  }
	  nargs = (int)(n / 2 - 1);
	} else {
	  gopm_pushcaptured(L, src, len, sl, n, 0);
	}
	lua_call(L, nargs, 1);
      }
      /* LVAsString: nil and false keep the match; other values but
      ** strings and numbers replace it with nothing.
      */
      ok = lua_toboolean(L, -1);
      if (!ok) {
	lua_pop(L, 1);
	lua_pushlstring(L, src + start, (end > start ? end : start) - start);
      } else if (!lua_isstring(L, -1)) {
	lua_pop(L, 1);
	lua_pushliteral(L, "");
      }
      luaL_addvalue(&b);
    }
    last = end;
  }
  if (last < len) luaL_addlstring(&b, src + last, len - last);
  luaL_pushresult(&b);
  lua_pushnumber(L, (lua_Number)nm);
  return 2;
}

/* ------------------------------------------------------------------------ */

LJLIB_CF(string_format)		LJLIB_REC(.)
{
  int retry = 0;
  SBuf *sb;
  do {
    sb = lj_buf_tmp_(L);
    retry = lj_strfmt_putarg(L, sb, 1, -retry);
  } while (retry > 0);
  setstrV(L, L->top-1, lj_buf_str(L, sb));
  lj_gc_check(L);
  return 1;
}

/* ------------------------------------------------------------------------ */

#include "lj_libdef.h"

LUALIB_API int luaopen_string(lua_State *L)
{
  GCtab *mt;
  global_State *g;
  LJ_LIB_REG(L, LUA_STRLIBNAME, string);
  mt = lj_tab_new(L, 0, 1);
  /* NOBARRIER: basemt is a GC root. */
  g = G(L);
  setgcref(basemt_it(g, LJ_TSTR), obj2gco(mt));
  settabV(L, lj_tab_setstr(L, mt, mmname_str(g, MM_index)), tabV(L->top-1));
  mt->nomm = (uint8_t)(~(1u<<MM_index));
#if LJ_HASBUFFER
  lj_lib_prereg(L, LUA_STRLIBNAME ".buffer", luaopen_string_buffer, tabV(L->top-1));
#endif
  return 1;
}

