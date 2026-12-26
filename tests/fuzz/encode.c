/* SPDX-License-Identifier: MIT */
/* The bytes are a program that builds a Lua value, cycles and odd keys included. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>

int luaopen_yyjson(lua_State *L);
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static const char script[] =
    "local json = ...\n"
    "local ctx = json.new({ max_depth = 50, max_size = 5000 })\n"
    "local styles = { 0, json.WRITE_PRETTY, json.WRITE_PRETTY_TWO_SPACES, json.WRITE_ESCAPE_UNICODE }\n"
    "local huge = 1 / 0\n"
    "return function(program)\n"
    "  local at = 0\n"
    "  local function byte() at = at + 1 return program:byte(at) or 0 end\n"
    "  local tables = { {} }\n"
    "  local function value()\n"
    "    local op = byte() % 14\n"
    "    if op == 0 then return true\n"
    "    elseif op == 1 then return json.null\n"
    "    elseif op == 2 then return byte()\n"
    "    elseif op == 3 then return -byte() * 2 ^ (byte() % 80)\n"
    "    elseif op == 4 then return byte() / (byte() + 1)\n"
    "    elseif op == 5 then local n = byte() at = at + n return program:sub(at - n + 1, at)\n"
    "    elseif op == 6 then return tostring(byte())\n"
    "    elseif op == 7 then return huge\n"
    "    elseif op == 8 then return print\n"
    "    elseif op == 9 then local t = json.new_array() tables[#tables + 1] = t return t\n"
    "    elseif op == 10 or op == 11 then local t = {} tables[#tables + 1] = t return t\n"
    "    elseif op == 12 then return tables[byte() % #tables + 1]\n"
    "    else return ('x'):rep(byte() * 8) end\n"
    "  end\n"
    "  local style = styles[byte() % 4 + 1]\n"
    "  while at < #program do\n"
    "    local t = tables[byte() % #tables + 1]\n"
    "    if byte() % 2 == 0 then t[#t + 1] = value()\n"
    "    else local k = value() if k == k then t[k] = value() end end\n"
    "  end\n"
    "  local out, err = ctx:encode(tables[1], style)\n"
    "  if not out then assert(type(err) == 'string') return end\n"
    "  assert(#out <= 5000, 'over max_size')\n"
    "  assert(ctx:decode(out))\n"
    "end\n";

static lua_State *L;

static void stop(void)
{
    lua_close(L);
}

static void start(void)
{
    L = luaL_newstate();

    if (!L || atexit(stop)) {
        abort();
    }
    luaL_openlibs(L);
    if (luaL_loadstring(L, script)) {
        abort();
    }
    lua_pushcfunction(L, luaopen_yyjson);
    lua_call(L, 0, 1);
    lua_call(L, 1, 1);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (!L) {
        start();
    }
    lua_pushvalue(L, 1);
    lua_pushlstring(L, (const char *)data, size);
    if (lua_pcall(L, 1, 0, 0)) {
        fprintf(stderr, "encode: %s\n", lua_tostring(L, -1));
        abort();
    }
    return 0;
}
