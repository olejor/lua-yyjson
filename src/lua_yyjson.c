/* SPDX-License-Identifier: MIT */
#include <inttypes.h>
#include <limits.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <lauxlib.h>
#include <lua.h>

#include "yyjson.h"

/* Two stack slots a level, and Lua 5.1 and LuaJIT give a C function 8,000. */
#define DEPTH_LIMIT 3000
#define DEPTH_DEFAULT 1000

#define SIZE_LIMIT ((size_t)1 << 30)
#define SIZE_DEFAULT ((size_t)16 << 20)

/* Work memory above this is given back after the call. */
#define KEEP_FRAMES 64

#define READ_FLAGS (YYJSON_READ_ALLOW_COMMENTS | YYJSON_READ_ALLOW_TRAILING_COMMAS | YYJSON_READ_BIGNUM_AS_RAW)
#define WRITE_FLAGS (YYJSON_WRITE_PRETTY | YYJSON_WRITE_PRETTY_TWO_SPACES | YYJSON_WRITE_ESCAPE_SLASHES | YYJSON_WRITE_ESCAPE_UNICODE)

#define CTX_TYPE "yyjson.ctx"
#define WORK_TYPE "yyjson.work"
#define ARRAY_TYPE "yyjson.array"
#define NULL_TYPE "yyjson.null"
#define NULL_VALUE "yyjson.null.value"

/* Every function of the module and of a context has these upvalues. */
#define UP_POOL lua_upvalueindex(1)
#define UP_ARRAY lua_upvalueindex(2)
#define UP_NULL lua_upvalueindex(3)
#define UPVALUES 3

#if LUA_VERSION_NUM < 502
#define lua_rawlen lua_objlen
#endif

typedef struct {
    size_t max_size;
    int max_depth;
} limits;

typedef struct {
    size_t left; /* children not yet read or written */
    int index;   /* index of the last array element */
    bool is_array;
    yyjson_val *next;      /* decode: the next child */
    yyjson_mut_val *table; /* encode: the container being filled */
    yyjson_mut_val *key;   /* encode: the key of the current child */
} frame;

/*
 * All memory a call holds outside Lua. A call takes it out of the pool and puts
 * it back at the end; after a Lua error in between, the collector frees it.
 */
typedef struct {
    yyjson_doc *doc;
    yyjson_mut_doc *mut;
    char *text;
    frame *frames;
    int cap;
} work;

static const limits default_limits = { SIZE_DEFAULT, DEPTH_DEFAULT };

static const char no_memory[] = "out of memory";
static const char too_deep[] = "nested deeper than %d levels";
static const char out_too_large[] = "output is larger than max_size";

/* --- work memory --- */

static void work_clear(work *w)
{
    yyjson_doc_free(w->doc);
    yyjson_mut_doc_free(w->mut);
    free(w->text);
    w->doc = NULL;
    w->mut = NULL;
    w->text = NULL;
    if (w->cap > KEEP_FRAMES) {
        free(w->frames);
        w->frames = NULL;
        w->cap = 0;
    }
}

static int work_gc(lua_State *L)
{
    work *w = luaL_checkudata(L, 1, WORK_TYPE);

    work_clear(w);
    free(w->frames);
    w->frames = NULL;
    w->cap = 0;
    return 0;
}

/* Pushes the work memory. A nested call, from a finalizer, gets its own. */
static work *work_take(lua_State *L)
{
    work *w;

    lua_rawgeti(L, UP_POOL, 1);
    w = lua_touserdata(L, -1);
    if (w) {
        lua_pushnil(L);
        lua_rawseti(L, UP_POOL, 1);
        return w;
    }
    lua_pop(L, 1);
    w = lua_newuserdata(L, sizeof(*w));
    *w = (work){ 0 };
    luaL_getmetatable(L, WORK_TYPE);
    lua_setmetatable(L, -2);
    return w;
}

/* `at` is where work_take pushed it. */
static void work_give(lua_State *L, work *w, int at)
{
    work_clear(w);
    lua_pushvalue(L, at);
    lua_rawseti(L, UP_POOL, 1);
}

static frame *frame_at(work *w, int depth)
{
    if (depth >= w->cap) {
        int cap = w->cap ? w->cap * 2 : 16;
        frame *frames = realloc(w->frames, (size_t)cap * sizeof(*frames));

        if (!frames) {
            return NULL;
        }
        w->frames = frames;
        w->cap = cap;
    }
    return &w->frames[depth];
}

/* --- decode --- */

static void push_number(lua_State *L, yyjson_val *val, lua_Integer flags)
{
    char digits[24];
    int len;

    if (yyjson_is_real(val)) {
        lua_pushnumber(L, yyjson_get_real(val));
        return;
    }
    if (yyjson_is_sint(val)) {
        int64_t i = yyjson_get_sint(val);

#if LUA_VERSION_NUM >= 503
        lua_pushinteger(L, i);
        return;
#else
        if (!(flags & YYJSON_READ_BIGNUM_AS_RAW) || i >= -((int64_t)1 << 53)) {
            lua_pushnumber(L, (lua_Number)i);
            return;
        }
        len = snprintf(digits, sizeof(digits), "%" PRId64, i);
#endif
    } else {
        uint64_t u = yyjson_get_uint(val);

#if LUA_VERSION_NUM >= 503
        if (u <= INT64_MAX) {
            lua_pushinteger(L, (lua_Integer)u);
            return;
        }
        if (!(flags & YYJSON_READ_BIGNUM_AS_RAW)) {
#else
        if (!(flags & YYJSON_READ_BIGNUM_AS_RAW) || u <= (uint64_t)1 << 53) {
#endif
            lua_pushnumber(L, (lua_Number)u);
            return;
        }
        len = snprintf(digits, sizeof(digits), "%" PRIu64, u);
    }
    lua_pushlstring(L, digits, (size_t)len);
}

static void push_scalar(lua_State *L, yyjson_val *val, lua_Integer flags)
{
    switch (yyjson_get_type(val)) {
    case YYJSON_TYPE_BOOL:
        lua_pushboolean(L, yyjson_get_bool(val));
        break;
    case YYJSON_TYPE_NUM:
        push_number(L, val, flags);
        break;
    case YYJSON_TYPE_STR:
        lua_pushlstring(L, yyjson_get_str(val), yyjson_get_len(val));
        break;
    case YYJSON_TYPE_RAW:
        lua_pushlstring(L, yyjson_get_raw(val), yyjson_get_len(val));
        break;
    default:
        lua_pushvalue(L, UP_NULL);
        break;
    }
}

/* Pushes the value of a whole document, or returns the reason it could not. */
static const char *push_document(lua_State *L, work *w, yyjson_val *val, int max_depth, lua_Integer flags)
{
    int depth = 0;

    for (;;) {
        frame *f;

        if (yyjson_is_ctn(val)) {
            size_t count = yyjson_get_len(val);
            bool is_array = yyjson_is_arr(val);

            if (depth >= max_depth) {
                return lua_pushfstring(L, too_deep, max_depth);
            }
            f = frame_at(w, depth);
            if (!f || !lua_checkstack(L, 4)) {
                return no_memory;
            }
            lua_createtable(L, is_array ? (int)count : 0, is_array ? 0 : (int)count);
            if (is_array) {
                lua_pushvalue(L, UP_ARRAY);
                lua_setmetatable(L, -2);
            }
            if (count) {
                f->left = count;
                f->index = 0;
                f->is_array = is_array;
                f->next = unsafe_yyjson_get_first(val);
                depth++;
                goto child;
            }
        } else {
            push_scalar(L, val, flags);
        }

        /* The finished value is on top; a parent it completes is finished too. */
        for (;;) {
            if (depth == 0) {
                return NULL;
            }
            f = &w->frames[depth - 1];
            if (f->is_array) {
                lua_rawseti(L, -2, ++f->index);
            } else {
                lua_rawset(L, -3);
            }
            if (--f->left) {
                break;
            }
            depth--;
        }

    child:
        f = &w->frames[depth - 1];
        val = f->next;
        if (!f->is_array) {
            lua_pushlstring(L, yyjson_get_str(val), yyjson_get_len(val));
            val++;
        }
        f->next = unsafe_yyjson_get_next(val);
    }
}

static int decode(lua_State *L, const limits *lim, int arg)
{
    size_t len;
    const char *json = luaL_checklstring(L, arg, &len);
    lua_Integer flags = luaL_optinteger(L, arg + 1, 0);
    yyjson_read_err err;
    const char *why;
    work *w;

    luaL_argcheck(L, !(flags & ~(lua_Integer)READ_FLAGS), arg + 1, "unknown flag");
    if (len > lim->max_size) {
        lua_pushnil(L);
        lua_pushliteral(L, "input is larger than max_size");
        return 2;
    }
    lua_settop(L, arg);
    w = work_take(L);
    /* Without YYJSON_READ_INSITU the reader copies its input and leaves it alone. */
    w->doc = yyjson_read_opts((char *)(uintptr_t)json, len, (yyjson_read_flag)flags, NULL, &err);
    if (!w->doc) {
        size_t line = 0, col = 0, chr = 0;

        work_give(L, w, arg + 1);
        lua_pushnil(L);
        if (err.code == YYJSON_READ_ERROR_MEMORY_ALLOCATION) {
            lua_pushstring(L, no_memory);
            return 2;
        }
        if (err.code == YYJSON_READ_ERROR_DEPTH) {
            lua_pushfstring(L, too_deep, lim->max_depth);
            return 2;
        }
        yyjson_locate_pos(json, len, err.pos, &line, &col, &chr);
        lua_pushfstring(L, "line %d, column %d: %s", (int)line, (int)col, err.msg);
        lua_pushinteger(L, (lua_Integer)err.pos + 1);
        return 3;
    }
    why = push_document(L, w, yyjson_doc_get_root(w->doc), lim->max_depth, flags);
    if (why) {
        lua_pushstring(L, why);
    }
    work_give(L, w, arg + 1);
    if (why) {
        lua_pushnil(L);
        lua_insert(L, -2);
        return 2;
    }
    return 1;
}

/* --- encode --- */

/*
 * True when the keys are exactly 1 to n, n > 0. Reads every key: without that a
 * list with a named key beside it would lose the key.
 */
static bool is_list(lua_State *L, size_t n)
{
    size_t count = 0;

    if (!n) {
        return false;
    }
    lua_pushnil(L);
    while (lua_next(L, -2)) {
        lua_Number key;

        lua_pop(L, 1);
        if (lua_type(L, -1) != LUA_TNUMBER) {
            lua_pop(L, 1);
            return false;
        }
        key = lua_tonumber(L, -1);
        if (key < 1 || key > (lua_Number)n || key != floor(key)) {
            lua_pop(L, 1);
            return false;
        }
        count++;
    }
    return count == n;
}

static bool is_marked(lua_State *L, int at)
{
    bool marked;

    if (!lua_getmetatable(L, at)) {
        return false;
    }
    marked = lua_rawequal(L, -1, UP_ARRAY);
    lua_pop(L, 1);
    return marked;
}

/* The number on top of the stack; NULL when it is not finite. */
static const char *number_value(lua_State *L, yyjson_mut_doc *doc, yyjson_mut_val **out)
{
    lua_Number num;

#if LUA_VERSION_NUM >= 503
    if (lua_isinteger(L, -1)) {
        *out = yyjson_mut_sint(doc, lua_tointeger(L, -1));
        return NULL;
    }
#endif
    num = lua_tonumber(L, -1);
    if (!isfinite(num)) {
        return "cannot encode NaN or infinity";
    }
#if LUA_VERSION_NUM < 503
    if (num == floor(num) && fabs(num) < 0x1p63 && !(num == 0 && signbit(num))) {
        *out = yyjson_mut_sint(doc, (int64_t)num);
        return NULL;
    }
#endif
    *out = yyjson_mut_real(doc, num);
    return NULL;
}

/* The key below the top of the stack. Adds its length to *used. */
static const char *key_value(lua_State *L, yyjson_mut_doc *doc, yyjson_mut_val **out, size_t *used)
{
    char digits[24];
    lua_Number num;
    size_t len;

    if (lua_type(L, -2) == LUA_TSTRING) {
        const char *str = lua_tolstring(L, -2, &len);

        *out = yyjson_mut_strn(doc, str, len);
        *used += len + 3;
        return NULL;
    }
    if (lua_type(L, -2) != LUA_TNUMBER) {
        return lua_pushfstring(L, "cannot encode a %s key", luaL_typename(L, -2));
    }
    num = lua_tonumber(L, -2);
    if (num != floor(num) || fabs(num) >= 0x1p63) {
        return "cannot encode a key that is a fraction";
    }
#if LUA_VERSION_NUM >= 503
    len = (size_t)snprintf(digits, sizeof(digits), "%" PRId64, (int64_t)lua_tointeger(L, -2));
#else
    len = (size_t)snprintf(digits, sizeof(digits), "%" PRId64, (int64_t)num);
#endif
    *out = yyjson_mut_strncpy(doc, digits, len);
    *used += len + 3;
    return NULL;
}

/*
 * Fills w->mut from the value on top of the stack, or returns the reason it
 * could not. The document points into the Lua strings, which the value keeps
 * alive: nothing here lets the collector run before the text is written.
 * `used` never exceeds the length of the text, so a table reached by many paths
 * is refused before it has grown the document.
 */
static const char *build_document(lua_State *L, work *w, const limits *lim, size_t indent)
{
    yyjson_mut_doc *doc = w->mut;
    size_t used = 0;
    int depth = 0;

    for (;;) {
        yyjson_mut_val *val = NULL;
        const char *why = NULL;
        size_t len;
        frame *f;

        switch (lua_type(L, -1)) {
        case LUA_TTABLE:
            if (depth >= lim->max_depth) {
                return lua_pushfstring(L, "nested deeper than %d levels, or a table that contains itself", lim->max_depth);
            }
            f = frame_at(w, depth);
            if (!f || !lua_checkstack(L, 6)) {
                return no_memory;
            }
            len = lua_rawlen(L, -1);
            f->is_array = is_marked(L, -1) || is_list(L, len);
            f->left = len;
            f->index = 0;
            f->table = f->is_array ? yyjson_mut_arr(doc) : yyjson_mut_obj(doc);
            if (!f->table) {
                return no_memory;
            }
            if (!f->is_array) {
                lua_pushnil(L);
            }
            used += 1;
            depth++;
            goto child;
        case LUA_TSTRING: {
            const char *str = lua_tolstring(L, -1, &len);

            val = yyjson_mut_strn(doc, str, len);
            used += len + 2;
            break;
        }
        case LUA_TNUMBER:
            why = number_value(L, doc, &val);
            used += 1;
            break;
        case LUA_TBOOLEAN:
            val = yyjson_mut_bool(doc, lua_toboolean(L, -1));
            used += 4;
            break;
        case LUA_TLIGHTUSERDATA:
        case LUA_TUSERDATA:
            /* Light NULL is ngx.null and cjson.null. */
            if (lua_rawequal(L, -1, UP_NULL) || !lua_touserdata(L, -1)) {
                val = yyjson_mut_null(doc);
                used += 4;
                break;
            }
            /* fall through */
        default:
            return lua_pushfstring(L, "cannot encode a %s", luaL_typename(L, -1));
        }
        if (why) {
            return why;
        }

        /* `val` is finished and still on top; a parent it completes is finished too. */
        for (;;) {
            if (!val) {
                return no_memory;
            }
            if (used > lim->max_size) {
                return out_too_large;
            }
            lua_pop(L, 1);
            if (depth == 0) {
                yyjson_mut_doc_set_root(doc, val);
                return NULL;
            }
            f = &w->frames[depth - 1];
            if (f->is_array) {
                yyjson_mut_arr_append(f->table, val);
            } else {
                yyjson_mut_obj_add(f->table, f->key, val);
            }

        child:
            f = &w->frames[depth - 1];
            if (f->is_array) {
                bool found = false;

                while (f->left && !found) {
                    f->left--;
                    lua_rawgeti(L, -1, ++f->index);
                    found = !lua_isnil(L, -1);
                    if (!found) {
                        lua_pop(L, 1);
                    }
                }
                if (found) {
                    break;
                }
            } else if (lua_next(L, -2)) {
                why = key_value(L, doc, &f->key, &used);
                if (why) {
                    return why;
                }
                if (!f->key) {
                    return no_memory;
                }
                break;
            }
            val = f->table;
            depth--;
        }
        used += 1 + (indent ? 1 + indent * (size_t)depth : 0);
    }
}

static int encode(lua_State *L, const limits *lim, int arg)
{
    lua_Integer flags = luaL_optinteger(L, arg + 1, 0);
    size_t indent = 0, len = 0;
    yyjson_write_err err;
    const char *why;
    work *w;

    luaL_argcheck(L, !lua_isnoneornil(L, arg), arg, "cannot encode nil, use null");
    luaL_argcheck(L, !(flags & ~(lua_Integer)WRITE_FLAGS), arg + 1, "unknown flag");
    if (flags & YYJSON_WRITE_PRETTY_TWO_SPACES) {
        indent = 2;
    } else if (flags & YYJSON_WRITE_PRETTY) {
        indent = 4;
    }
    lua_settop(L, arg);
    w = work_take(L);
    w->mut = yyjson_mut_doc_new(NULL);
    lua_pushvalue(L, arg);
    why = w->mut ? build_document(L, w, lim, indent) : no_memory;
    if (!why) {
        w->text = yyjson_mut_write_opts(w->mut, (yyjson_write_flag)flags, NULL, &len, &err);
        if (!w->text) {
            why = err.code == YYJSON_WRITE_ERROR_MEMORY_ALLOCATION ? no_memory : err.msg;
        } else if (len > lim->max_size) {
            why = out_too_large;
        }
    }
    if (why) {
        lua_pushstring(L, why);
        work_give(L, w, arg + 1);
        lua_pushnil(L);
        lua_insert(L, -2);
        return 2;
    }
    lua_pushlstring(L, w->text, len);
    work_give(L, w, arg + 1);
    return 1;
}

/* --- the module --- */

static int mod_encode(lua_State *L)
{
    return encode(L, &default_limits, 1);
}

static int mod_decode(lua_State *L)
{
    return decode(L, &default_limits, 1);
}

static int ctx_encode(lua_State *L)
{
    return encode(L, luaL_checkudata(L, 1, CTX_TYPE), 2);
}

static int ctx_decode(lua_State *L)
{
    return decode(L, luaL_checkudata(L, 1, CTX_TYPE), 2);
}

/* The whole number on top of the stack, from 1 to max. */
static size_t check_limit(lua_State *L, const char *name, size_t max)
{
    lua_Number num = lua_tonumber(L, -1);

    if (lua_type(L, -1) != LUA_TNUMBER || !(num >= 1 && num <= (lua_Number)max) || num != floor(num)) {
        luaL_error(L, "%s must be a whole number from 1 to %d", name, (int)max);
    }
    return (size_t)num;
}

static int mod_new(lua_State *L)
{
    limits lim = default_limits;
    limits *ctx;

    if (!lua_isnoneornil(L, 1)) {
        luaL_checktype(L, 1, LUA_TTABLE);
        lua_settop(L, 1);
        lua_pushnil(L);
        while (lua_next(L, 1)) {
            const char *name = lua_type(L, -2) == LUA_TSTRING ? lua_tostring(L, -2) : "";

            if (strcmp(name, "max_size") == 0) {
                lim.max_size = check_limit(L, name, SIZE_LIMIT);
            } else if (strcmp(name, "max_depth") == 0) {
                lim.max_depth = (int)check_limit(L, name, DEPTH_LIMIT);
            } else {
                return luaL_error(L, "unknown option '%s'", name);
            }
            lua_pop(L, 1);
        }
    }
    ctx = lua_newuserdata(L, sizeof(*ctx));
    *ctx = lim;
    luaL_getmetatable(L, CTX_TYPE);
    lua_setmetatable(L, -2);
    return 1;
}

static int mod_array(lua_State *L)
{
    if (!lua_istable(L, 1)) {
        lua_pushnil(L);
        lua_pushliteral(L, "array expects a table");
        return 2;
    }
    lua_settop(L, 1);
    lua_pushvalue(L, UP_ARRAY);
    lua_setmetatable(L, 1);
    return 1;
}

static int mod_new_array(lua_State *L)
{
    lua_Integer n = luaL_optinteger(L, 1, 0);

    /* Only a hint for the first allocation. */
    if (n < 0) {
        n = 0;
    } else if (n > 1 << 20) {
        n = 1 << 20;
    }
    lua_createtable(L, (int)n, 0);
    lua_pushvalue(L, UP_ARRAY);
    lua_setmetatable(L, -2);
    return 1;
}

static int mod_is_array(lua_State *L)
{
    luaL_checkany(L, 1);
    lua_pushboolean(L, lua_istable(L, 1) && is_marked(L, 1));
    return 1;
}

static const luaL_Reg module_functions[] = {
    { "encode", mod_encode },
    { "decode", mod_decode },
    { "new", mod_new },
    { "array", mod_array },
    { "new_array", mod_new_array },
    { "is_array", mod_is_array },
    { NULL, NULL },
};

static const luaL_Reg ctx_methods[] = {
    { "encode", ctx_encode },
    { "decode", ctx_decode },
    { NULL, NULL },
};

/* Fills the table on top; the upvalues are the values from `up` on. */
static void set_functions(lua_State *L, const luaL_Reg *reg, int up)
{
    for (; reg->name; reg++) {
        for (int i = 0; i < UPVALUES; i++) {
            lua_pushvalue(L, up + i);
        }
        lua_pushcclosure(L, reg->func, UPVALUES);
        lua_setfield(L, -2, reg->name);
    }
}

static int null_tostring(lua_State *L)
{
    lua_pushliteral(L, "null");
    return 1;
}

/*
 * Pushes null, one for each Lua state however often the module is loaded. The
 * registry keeps it: a global or the module table can be changed by the program.
 */
static void push_null(lua_State *L)
{
    lua_getfield(L, LUA_REGISTRYINDEX, NULL_VALUE);
    if (!lua_isnil(L, -1)) {
        return;
    }
    lua_pop(L, 1);
    lua_newuserdata(L, 1);
    luaL_newmetatable(L, NULL_TYPE);
    lua_pushcfunction(L, null_tostring);
    lua_setfield(L, -2, "__tostring");
    lua_newtable(L);
    lua_setfield(L, -2, "__index");
    lua_setmetatable(L, -2);
    lua_pushvalue(L, -1);
    lua_setfield(L, LUA_REGISTRYINDEX, NULL_VALUE);
}

__attribute__((visibility("default"))) int luaopen_yyjson(lua_State *L);

int luaopen_yyjson(lua_State *L)
{
    const struct {
        const char *name;
        uint32_t value;
    } flags[] = {
        { "READ_NOFLAG", YYJSON_READ_NOFLAG },
        { "READ_ALLOW_COMMENTS", YYJSON_READ_ALLOW_COMMENTS },
        { "READ_ALLOW_TRAILING_COMMAS", YYJSON_READ_ALLOW_TRAILING_COMMAS },
        { "READ_BIG_NUMBERS_AS_STRINGS", YYJSON_READ_BIGNUM_AS_RAW },
        { "WRITE_NOFLAG", YYJSON_WRITE_NOFLAG },
        { "WRITE_PRETTY", YYJSON_WRITE_PRETTY },
        { "WRITE_PRETTY_TWO_SPACES", YYJSON_WRITE_PRETTY_TWO_SPACES },
        { "WRITE_ESCAPE_SLASHES", YYJSON_WRITE_ESCAPE_SLASHES },
        { "WRITE_ESCAPE_UNICODE", YYJSON_WRITE_ESCAPE_UNICODE },
    };
    int up;

    luaL_newmetatable(L, WORK_TYPE);
    lua_pushcfunction(L, work_gc);
    lua_setfield(L, -2, "__gc");
    lua_pop(L, 1);

    lua_createtable(L, 1, 0);
    up = lua_gettop(L);
    luaL_newmetatable(L, ARRAY_TYPE);
    push_null(L);

    luaL_newmetatable(L, CTX_TYPE);
    lua_newtable(L);
    set_functions(L, ctx_methods, up);
    lua_setfield(L, -2, "__index");
    lua_pop(L, 1);

    lua_newtable(L);
    set_functions(L, module_functions, up);
    for (size_t i = 0; i < sizeof(flags) / sizeof(flags[0]); i++) {
        lua_pushinteger(L, (lua_Integer)flags[i].value);
        lua_setfield(L, -2, flags[i].name);
    }
    push_null(L);
    lua_setfield(L, -2, "null");
    lua_pushliteral(L, LUA_YYJSON_VERSION);
    lua_setfield(L, -2, "_VERSION");
    lua_pushliteral(L, YYJSON_VERSION_STRING);
    lua_setfield(L, -2, "_YYJSON_VERSION");
    return 1;
}
