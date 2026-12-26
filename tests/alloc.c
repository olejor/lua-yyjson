/* SPDX-License-Identifier: MIT */
/*
 * Fails the n-th allocation of a run, for every n until a run needs fewer: once
 * alone, and once with every later one, since Lua 5.2 and later collect and try
 * again. Each run ends with a value or an error, and leaves nothing allocated.
 */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>

int luaopen_yyjson(lua_State *L);

void *__real_malloc(size_t size);
void *__real_realloc(void *ptr, size_t size);
void __real_free(void *ptr);
void *__wrap_malloc(size_t size);
void *__wrap_realloc(void *ptr, size_t size);
void __wrap_free(void *ptr);

static long live;
static long until_failure = -1;
static bool failed;
static bool stays;

static bool fails(void)
{
    if (until_failure < 0) {
        return false;
    }
    if (until_failure > 0) {
        until_failure--;
        return false;
    }
    if (!stays) {
        until_failure = -1;
    }
    failed = true;
    return true;
}

void *__wrap_malloc(size_t size)
{
    void *ptr = fails() ? NULL : __real_malloc(size);

    live += ptr != NULL;
    return ptr;
}

void *__wrap_realloc(void *ptr, size_t size)
{
    void *moved = fails() ? NULL : __real_realloc(ptr, size);

    live += !ptr && moved;
    return moved;
}

void __wrap_free(void *ptr)
{
    live -= ptr != NULL;
    __real_free(ptr);
}

static void *lua_memory(void *ud, void *ptr, size_t osize, size_t nsize)
{
    (void)ud;
    if (!nsize) {
        __wrap_free(ptr);
        return NULL;
    }
    /* Lua requires that shrinking works. */
    if (ptr && nsize <= osize) {
        return __real_realloc(ptr, nsize);
    }
    return __wrap_realloc(ptr, nsize);
}

static const char script[] =
    "local json, deep, text, light_null, light = ...\n"
    "local v, err = json.decode(text)\n"
    "if not v then return err end\n"
    "local out, err2 = json.encode(v, json.WRITE_PRETTY)\n"
    "if not out then return err2 end\n"
    "v, err = json.decode(deep)\n"
    "if not v then return err end\n"
    "out, err2 = json.encode(v)\n"
    "if not out then return err2 end\n"
    "assert(out == deep, 'changed')\n"
    "assert(json.encode({ light_null }) == '[null]', 'light null')\n"
    "assert(not json.encode({ light }), 'other light userdata')\n"
    "v, err = json.decode('[1,x')\n"
    "assert(not v)\n"
    "return err\n";

static const char text[] = "{\"a\":[1,2.5,null,true,{\"b\":\"text\",\"c\":[]}],\"d\":{\"1\":-3}}";

/* 0: ended with a value; 1: ended with an error value; 2: raised; -1: wrong. */
static int run(long nth)
{
    char deep[201];
    lua_State *L;
    int result;

    for (int i = 0; i < 100; i++) {
        deep[i] = '[';
        deep[199 - i] = ']';
    }
    deep[200] = '\0';
    live = 0;
    failed = false;
    L = lua_newstate(lua_memory, NULL);
    if (!L) {
        return -1;
    }
    luaL_openlibs(L);
    if (luaL_loadstring(L, script)) {
        lua_close(L);
        return -1;
    }
    lua_pushcfunction(L, luaopen_yyjson);
    if (lua_pcall(L, 0, 1, 0)) {
        lua_close(L);
        return -1;
    }
    lua_pushstring(L, deep);
    lua_pushstring(L, text);
    lua_pushlightuserdata(L, NULL);
    lua_pushlightuserdata(L, &live);
    until_failure = nth;
    if (lua_pcall(L, 5, 1, 0)) {
        result = failed ? 2 : -1;
    } else {
        const char *got = lua_tostring(L, -1);

        result = got && got[0] == 'o' ? 1 : 0;
    }
    if (result < 0) {
        fprintf(stderr, "allocation %ld: %s\n", nth, lua_tostring(L, -1));
    }
    until_failure = -1;
    /* The state is still usable after a failure. */
    if (luaL_dostring(L, "return 1")) {
        result = -1;
    }
    lua_close(L);
    if (live) {
        fprintf(stderr, "allocation %ld: %ld blocks left\n", nth, live);
        return -1;
    }
    return result;
}

int main(void)
{
    long counts[3] = { 0, 0, 0 };
    long total = 0;

    for (int mode = 0; mode < 2; mode++) {
        stays = mode == 1;
        for (long nth = 0; nth == 0 || failed; nth++) {
            int result = run(nth);

            if (result < 0) {
                return 1;
            }
            counts[result]++;
            total += failed;
        }
    }
    if (!counts[1] || !counts[2]) {
        fprintf(stderr, "alloc: the failures never reached the module\n");
        return 1;
    }
    printf("alloc: %ld failures, %ld as an error value, %ld raised by Lua\n", total, counts[1], counts[2]);
    return 0;
}
