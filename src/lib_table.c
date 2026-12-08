/*
** Table library.
** Copyright (C) 2005-2026 Mike Pall. See Copyright Notice in luajit.h
**
** Major portions taken verbatim or adapted from the Lua interpreter.
** Copyright (C) 1994-2008 Lua.org, PUC-Rio. See Copyright Notice in lua.h
*/

#define lib_table_c
#define LUA_LIB

#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"

#include "lj_obj.h"
#include "lj_gc.h"
#include "lj_err.h"
#include "lj_buf.h"
#include "lj_tab.h"
#include "lj_str.h"
#include "lj_strfmt.h"
#include "lj_ff.h"
#include "lj_lib.h"

/* ------------------------------------------------------------------------ */

#define LJLIB_MODULE_table

LJLIB_LUA(table_foreachi) /*
  function(t, f)
    CHECK_tab(t)
    CHECK_func(f)
    for i=1,#t do
      local r = f(i, t[i])
      if r ~= nil then return r end
    end
  end
*/

LJLIB_LUA(table_foreach) /*
  function(t, f)
    CHECK_tab(t)
    CHECK_func(f)
    for k, v in PAIRS(t) do
      local r = f(k, v)
      if r ~= nil then return r end
    end
  end
*/

LJLIB_LUA(table_getn) /*
  function(t)
    CHECK_tab(t)
    return #t
  end
*/

LJLIB_CF(table_maxn)
{
  GCtab *t = lj_lib_checktab(L, 1);
  TValue *array = tvref(t->array);
  Node *node;
  lua_Number m = 0;
  ptrdiff_t i;
  for (i = (ptrdiff_t)t->asize - 1; i >= 0; i--)
    if (!tvisnil(&array[i])) {
      m = (lua_Number)(int32_t)i;
      break;
    }
  node = noderef(t->node);
  for (i = (ptrdiff_t)t->hmask; i >= 0; i--)
    if (!tvisnil(&node[i].val) && tvisnumber(&node[i].key)) {
      lua_Number n = numberVnum(&node[i].key);
      if (n > m) m = n;
    }
  setnumV(L->top-1, m);
  return 1;
}

/* XRAY: t[i] = v raw, for any int (past int32: a number key). */
static void tab_gosetint(lua_State *L, GCtab *t, int64_t i, cTValue *v)
{
  TValue *dst;
  if (i >= INT32_MIN && i <= INT32_MAX) {
    dst = lj_tab_setint(L, t, (int32_t)i);
  } else {
    TValue key;
    setnumV(&key, (lua_Number)i);
    dst = lj_tab_set(L, t, &key);
  }
  copyTV(L, dst, v);
  lj_gc_anybarriert(L, t);
}

/* XRAY: gopher-lua tableInsert: Append (a nil appends nothing) or Insert;
** more arguments are ignored.
*/
LJLIB_CF(table_insert)		LJLIB_REC(.)
{
  GCtab *t = lj_lib_checktab(L, 1);
  int nargs = (int)(L->top - L->base);
  int64_t pos, len, i;
  if (nargs == 1) lj_lib_goerror(L, "wrong number of arguments");
  if (nargs == 2) {
    if (!tvisnil(L->base+1))
      tab_gosetint(L, t, (int64_t)lj_tab_len(t) + 1, L->base+1);
    return 0;
  }
  pos = lj_lib_checkgoint(L, 2);
  len = (int64_t)lj_tab_len(t);
  if (pos <= len && pos > 0) {
    for (i = len; i >= pos; i--) {
      /* The set may invalidate the get pointer, so do it first. */
      TValue *dst = lj_tab_setint(L, t, (int32_t)i + 1);
      cTValue *src = lj_tab_getint(t, (int32_t)i);
      if (src) copyTV(L, dst, src); else setnilV(dst);
    }
    lj_gc_anybarriert(L, t);
  }
  tab_gosetint(L, t, pos, L->base+2);
  return 0;
}

/* XRAY: gopher-lua tableRemove: below 1 (or no position) the last goes. */
LJLIB_CF(table_remove)
{
  GCtab *t = lj_lib_checktab(L, 1);
  int64_t pos = L->top - L->base == 1 ? -1 : lj_lib_checkgoint(L, 2);
  int64_t len = (int64_t)lj_tab_len(t), i, from, k;
  cTValue *o;
  if (len == 0) {
    setnilV(L->top++);
    return 1;
  }
  i = (int64_t)((uint64_t)pos - 1);
  if (i >= len) {
    setnilV(L->top++);
    return 1;
  }
  from = (i == len - 1 || i < 0) ? len : pos;
  o = lj_tab_getint(t, (int32_t)from);
  if (o) copyTV(L, L->top++, o); else setnilV(L->top++);
  for (k = from; k < len; k++) {
    TValue *dst = lj_tab_setint(L, t, (int32_t)k);
    cTValue *src = lj_tab_getint(t, (int32_t)k + 1);
    if (src) copyTV(L, dst, src); else setnilV(dst);
  }
  setnilV(lj_tab_setint(L, t, (int32_t)len));
  lj_gc_anybarriert(L, t);
  return 1;
}


LJLIB_LUA(table_move) /*
  function(a1, f, e, t, a2)
    CHECK_tab(a1)
    CHECK_int(f)
    CHECK_int(e)
    CHECK_int(t)
    if a2 == nil then a2 = a1 end
    CHECK_tab(a2)
    if e >= f then
      local d = t - f
      if t > e or t <= f or a2 ~= a1 then
	for i=f,e do a2[i+d] = a1[i] end
      else
	for i=e,f,-1 do a2[i+d] = a1[i] end
      end
    end
    return a2
  end
*/

/* XRAY: gopher-lua's type name of a value (NULL is nil). */
static const char *tab_gotypename(cTValue *o)
{
  if (!o || tvisnil(o)) return "nil";
  if (tvisbool(o)) return "boolean";
  if (tvisnumber(o)) return "number";
  if (tvisstr(o)) return "string";
  if (tvistab(o)) return "table";
  if (tvisfunc(o)) return "function";
  if (tvisthread(o)) return "thread";
  return "userdata";
}

/* XRAY: gopher-lua tableConcat. */
LJLIB_CF(table_concat)		LJLIB_REC(.)
{
  GCtab *t = lj_lib_checktab(L, 1);
  GCstr *sep = lj_lib_optgostr(L, 2);
  int64_t len = (int64_t)lj_tab_len(t);
  int64_t i = lj_lib_optgoint(L, 3, 1), e = lj_lib_optgoint(L, 4, len);
  SBuf *sb, *sbx;
  if (L->top - L->base == 3 && (i > len || i < 1)) {
    setstrV(L, L->top-1, &G(L)->strempty);
    return 1;
  }
  if (i > len) i = len;
  if (i < 1) i = 1;
  if (e > len) e = len;
  if (e < i) {
    setstrV(L, L->top-1, &G(L)->strempty);
    return 1;
  }
  if (i == e) {  /* stringConcat of one value is the value: a number stays. */
    cTValue *o = lj_tab_getint(t, (int32_t)i);
    if (o && tvisnumber(o)) {
      copyTV(L, L->top-1, o);
      return 1;
    }
  }
  sb = lj_buf_tmp_(L);
  sbx = lj_buf_puttab(sb, t, sep, (int32_t)i, (int32_t)e);
  if (LJ_UNLIKELY(!sbx)) {  /* Error: bad element type. */
    int32_t idx = (int32_t)(intptr_t)sb->w;
    cTValue *o = lj_tab_getint(t, idx);
    lj_strfmt_pushf(L, "invalid value (%s) at index %d in table for concat",
		    tab_gotypename(o), idx);
    lj_lib_goerror(L, strVdata(L->top-1));
  }
  setstrV(L, L->top-1, lj_buf_str(L, sbx));
  lj_gc_check(L);
  return 1;
}

/* ------------------------------------------------------------------------ */

/* XRAY: gopher-lua tableSort: Go's sort.Sort (pattern-defeating quicksort,
** sort/zsortinterface.go) over t[1..#t], with the comparator or gopher-lua's
** lessThan. Equal elements end up where Go puts them.
*/
typedef struct GoSort {
  lua_State *L;
  GCtab *t;
  int comp;
} GoSort;

static void gosort_get(GoSort *d, int32_t i)
{
  cTValue *o = lj_tab_getint(d->t, i + 1);
  if (o) copyTV(d->L, d->L->top++, o); else setnilV(d->L->top++);
}

static int gosort_less(GoSort *d, int32_t i, int32_t j)
{
  lua_State *L = d->L;
  TValue *a, *b;
  int r;
  if (d->comp) {
    copyTV(L, L->top++, L->base+1);
    gosort_get(d, i);
    gosort_get(d, j);
    lua_call(L, 2, 1);
    r = tvistruecond(L->top-1);
    L->top--;
    return r;
  }
  gosort_get(d, i);
  gosort_get(d, j);
  a = L->top-2; b = L->top-1;
  if (tvisnumber(a) && tvisnumber(b)) {
    r = numberVnum(a) < numberVnum(b);
  } else if (tvisstr(a) && tvisstr(b)) {
    r = lj_str_cmp(strV(a), strV(b)) < 0;
  } else if (lua_type(L, -2) != lua_type(L, -1) || tvisnumber(a)) {
    lj_strfmt_pushf(L, "attempt to compare %s with %s",
		    lua_typename(L, lua_type(L, -2)),
		    lua_typename(L, lua_type(L, -1)));
    lj_lib_goerror(L, strVdata(L->top-1));
  } else {
    r = lua_lessthan(L, -2, -1);  /* __lt, or the comparison error. */
  }
  L->top -= 2;
  return r;
}

static void gosort_swap(GoSort *d, int32_t i, int32_t j)
{
  lua_State *L = d->L;
  TValue a, b, *o;
  cTValue *p;
  if ((p = lj_tab_getint(d->t, i + 1))) copyTV(L, &a, p); else setnilV(&a);
  if ((p = lj_tab_getint(d->t, j + 1))) copyTV(L, &b, p); else setnilV(&b);
  o = lj_tab_setint(L, d->t, i + 1);
  copyTV(L, o, &b);
  o = lj_tab_setint(L, d->t, j + 1);
  copyTV(L, o, &a);
  lj_gc_anybarriert(L, d->t);
}

static void gosort_insertion(GoSort *d, int32_t a, int32_t b)
{
  int32_t i, j;
  for (i = a + 1; i < b; i++)
    for (j = i; j > a && gosort_less(d, j, j - 1); j--)
      gosort_swap(d, j, j - 1);
}

static void gosort_siftdown(GoSort *d, int32_t lo, int32_t hi, int32_t first)
{
  int32_t root = lo;
  for (;;) {
    int32_t child = 2 * root + 1;
    if (child >= hi) return;
    if (child + 1 < hi && gosort_less(d, first + child, first + child + 1))
      child++;
    if (!gosort_less(d, first + root, first + child)) return;
    gosort_swap(d, first + root, first + child);
    root = child;
  }
}

static void gosort_heap(GoSort *d, int32_t a, int32_t b)
{
  int32_t first = a, hi = b - a, i;
  for (i = (hi - 1) / 2; i >= 0 && hi > 0; i--)
    gosort_siftdown(d, i, hi, first);
  for (i = hi - 1; i >= 0; i--) {
    gosort_swap(d, first, first + i);
    gosort_siftdown(d, 0, i, first);
  }
}

static int32_t gosort_order2(GoSort *d, int32_t a, int32_t b, int *swaps,
			     int32_t *hi)
{
  if (gosort_less(d, b, a)) {
    (*swaps)++;
    *hi = a;
    return b;
  }
  *hi = b;
  return a;
}

static int32_t gosort_median(GoSort *d, int32_t a, int32_t b, int32_t c,
			     int *swaps)
{
  int32_t hi;
  a = gosort_order2(d, a, b, swaps, &b);
  b = gosort_order2(d, b, c, swaps, &c);
  gosort_order2(d, a, b, swaps, &hi);
  return hi;
}

/* choosePivot: the pivot; *hint 0 unknown, 1 increasing, 2 decreasing. */
static int32_t gosort_pivot(GoSort *d, int32_t a, int32_t b, int *hint)
{
  int32_t l = b - a, i = a + l / 4, j = a + l / 4 * 2, k = a + l / 4 * 3;
  int swaps = 0;
  if (l >= 8) {
    if (l >= 50) {
      i = gosort_median(d, i - 1, i, i + 1, &swaps);
      j = gosort_median(d, j - 1, j, j + 1, &swaps);
      k = gosort_median(d, k - 1, k, k + 1, &swaps);
    }
    j = gosort_median(d, i, j, k, &swaps);
  }
  *hint = swaps == 0 ? 1 : swaps == 12 ? 2 : 0;
  return j;
}

static void gosort_reverse(GoSort *d, int32_t a, int32_t b)
{
  int32_t i = a, j = b - 1;
  for (; i < j; i++, j--) gosort_swap(d, i, j);
}

static void gosort_breakpatterns(GoSort *d, int32_t a, int32_t b)
{
  int32_t length = b - a, idx;
  if (length >= 8) {
    uint64_t random = (uint64_t)length;
    uint32_t modulus = 1;
    while (modulus <= (uint32_t)length) modulus <<= 1;
    for (idx = a + (length / 4) * 2 - 1; idx <= a + (length / 4) * 2 + 1;
	 idx++) {
      uint32_t other;
      random ^= random << 13;
      random ^= random >> 7;
      random ^= random << 17;
      other = (uint32_t)random & (modulus - 1);
      if (other >= (uint32_t)length) other -= (uint32_t)length;
      gosort_swap(d, idx, a + (int32_t)other);
    }
  }
}

static int gosort_partialinsertion(GoSort *d, int32_t a, int32_t b)
{
  int32_t i = a + 1, j;
  int step;
  for (step = 0; step < 5; step++) {
    while (i < b && !gosort_less(d, i, i - 1)) i++;
    if (i == b) return 1;
    if (b - a < 50) return 0;
    gosort_swap(d, i, i - 1);
    if (i - a >= 2) {
      for (j = i - 1; j >= 1; j--) {
	if (!gosort_less(d, j, j - 1)) break;
	gosort_swap(d, j, j - 1);
      }
    }
    if (b - i >= 2) {
      for (j = i + 1; j < b; j++) {
	if (!gosort_less(d, j, j - 1)) break;
	gosort_swap(d, j, j - 1);
      }
    }
  }
  return 0;
}

static int32_t gosort_partition(GoSort *d, int32_t a, int32_t b,
				int32_t pivot, int *already)
{
  int32_t i = a + 1, j = b - 1;
  gosort_swap(d, a, pivot);
  while (i <= j && gosort_less(d, i, a)) i++;
  while (i <= j && !gosort_less(d, j, a)) j--;
  if (i > j) {
    gosort_swap(d, j, a);
    *already = 1;
    return j;
  }
  gosort_swap(d, i, j);
  i++; j--;
  for (;;) {
    while (i <= j && gosort_less(d, i, a)) i++;
    while (i <= j && !gosort_less(d, j, a)) j--;
    if (i > j) break;
    gosort_swap(d, i, j);
    i++; j--;
  }
  gosort_swap(d, j, a);
  *already = 0;
  return j;
}

static int32_t gosort_partitionequal(GoSort *d, int32_t a, int32_t b,
				     int32_t pivot)
{
  int32_t i = a + 1, j = b - 1;
  gosort_swap(d, a, pivot);
  for (;;) {
    while (i <= j && !gosort_less(d, a, i)) i++;
    while (i <= j && gosort_less(d, a, j)) j--;
    if (i > j) break;
    gosort_swap(d, i, j);
    i++; j--;
  }
  return i;
}

static void gosort_pdq(GoSort *d, int32_t a, int32_t b, int limit)
{
  int wasbalanced = 1, waspartitioned = 1;
  for (;;) {
    int32_t length = b - a, pivot, mid, left, right;
    int hint, already;
    if (length <= 12) {
      gosort_insertion(d, a, b);
      return;
    }
    if (limit == 0) {
      gosort_heap(d, a, b);
      return;
    }
    if (!wasbalanced) {
      gosort_breakpatterns(d, a, b);
      limit--;
    }
    pivot = gosort_pivot(d, a, b, &hint);
    if (hint == 2) {
      gosort_reverse(d, a, b);
      pivot = (b - 1) - (pivot - a);
      hint = 1;
    }
    if (wasbalanced && waspartitioned && hint == 1 &&
	gosort_partialinsertion(d, a, b))
      return;
    if (a > 0 && !gosort_less(d, a - 1, pivot)) {
      a = gosort_partitionequal(d, a, b, pivot);
      continue;
    }
    mid = gosort_partition(d, a, b, pivot, &already);
    waspartitioned = already;
    left = mid - a;
    right = b - mid;
    if (left < right) {
      wasbalanced = left >= length / 8;
      gosort_pdq(d, a, mid, limit);
      a = mid + 1;
    } else {
      wasbalanced = right >= length / 8;
      gosort_pdq(d, mid + 1, b, limit);
      b = mid;
    }
  }
}

LJLIB_CF(table_sort)
{
  GoSort d;
  int32_t n;
  d.L = L;
  d.t = lj_lib_checktab(L, 1);
  d.comp = L->top - L->base != 1;
  if (d.comp) lj_lib_checkfunc(L, 2);
  n = (int32_t)lj_tab_len(d.t);
  if (n > 1) {
    int limit = 0;
    while ((1u << limit) <= (uint32_t)n) limit++;  /* bits.Len(n) */
    lua_checkstack(L, 8);
    L->top = L->base + 2;  /* Above the arguments. */
    if (!d.comp) setnilV(L->base+1);
    gosort_pdq(&d, 0, n, limit);
  }
  return 0;
}

/* ------------------------------------------------------------------------ */

#if LJ_52
LJLIB_PUSH("n")
LJLIB_CF(table_pack)
{
  TValue *array, *base = L->base;
  MSize i, n = (uint32_t)(L->top - base);
  GCtab *t = lj_tab_new(L, n ? n+1 : 0, 1);
  /* NOBARRIER: The table is new (marked white). */
  setintV(lj_tab_setstr(L, t, strV(lj_lib_upvalue(L, 1))), (int32_t)n);
  for (array = tvref(t->array) + 1, i = 0; i < n; i++)
    copyTV(L, &array[i], &base[i]);
  settabV(L, base, t);
  L->top = base+1;
  lj_gc_check(L);
  return 1;
}
#endif

LJLIB_NOREG LJLIB_CF(table_new)		LJLIB_REC(.)
{
  int32_t a = lj_lib_checkint(L, 1);
  int32_t h = lj_lib_checkint(L, 2);
  lua_createtable(L, a, h);
  return 1;
}

LJLIB_NOREG LJLIB_CF(table_clear)	LJLIB_REC(.)
{
  lj_tab_clear(lj_lib_checktab(L, 1));
  return 0;
}

static int luaopen_table_new(lua_State *L)
{
  return lj_lib_postreg(L, lj_cf_table_new, FF_table_new, "new");
}

static int luaopen_table_clear(lua_State *L)
{
  return lj_lib_postreg(L, lj_cf_table_clear, FF_table_clear, "clear");
}

/* ------------------------------------------------------------------------ */

#include "lj_libdef.h"

LUALIB_API int luaopen_table(lua_State *L)
{
  LJ_LIB_REG(L, LUA_TABLIBNAME, table);
#if LJ_52
  lua_getglobal(L, "unpack");
  lua_setfield(L, -2, "unpack");
#endif
  lj_lib_prereg(L, LUA_TABLIBNAME ".new", luaopen_table_new, tabV(L->top-1));
  lj_lib_prereg(L, LUA_TABLIBNAME ".clear", luaopen_table_clear, tabV(L->top-1));
  return 1;
}

