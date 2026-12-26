/* SPDX-License-Identifier: MIT */
/* The first byte chooses the flags and the limits, the rest is the text. */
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
    "local small = json.new({ max_depth = 8, max_size = 256 })\n"
    "local large = json.new({ max_depth = 3000 })\n"
    "local flags = { json.READ_ALLOW_COMMENTS, json.READ_ALLOW_TRAILING_COMMAS, json.READ_BIG_NUMBERS_AS_STRINGS }\n"
    "local styles = { 0, json.WRITE_PRETTY, json.WRITE_ESCAPE_UNICODE, json.WRITE_ESCAPE_SLASHES }\n"
    /* Compares two trees without recursion; returns the depth. */
    "local function depth_of(a, b)\n"
    "  local todo, deepest = { { a, b, 1 } }, 0\n"
    "  while #todo > 0 do\n"
    "    local pair = table.remove(todo)\n"
    "    local x, y, depth = pair[1], pair[2], pair[3]\n"
    "    if type(x) == 'table' then\n"
    "      assert(type(y) == 'table' and json.is_array(x) == json.is_array(y), 'another type')\n"
    "      deepest = math.max(deepest, depth)\n"
    "      for k, v in pairs(x) do todo[#todo + 1] = { v, y[k], depth + 1 } end\n"
    "      for k in pairs(y) do assert(x[k] ~= nil, 'a new key') end\n"
    "    else\n"
    "      assert(x == y, 'another value')\n"
    "    end\n"
    "  end\n"
    "  return deepest\n"
    "end\n"
    "return function(choice, text)\n"
    "  local sum = 0\n"
    "  for i = 1, 3 do\n"
    "    if choice % 2 == 1 then sum = sum + flags[i] end\n"
    "    choice = math.floor(choice / 2)\n"
    "  end\n"
    "  local limited = choice % 2 == 1\n"
    "  local style = styles[math.floor(choice / 2) % 4 + 1]\n"
    "  local v, err, at = (limited and small or large):decode(text, sum)\n"
    "  if v == nil then\n"
    "    assert(type(err) == 'string')\n"
    "    assert(at == nil or (at >= 1 and at <= #text + 1), 'position outside the text')\n"
    "    return\n"
    "  end\n"
    "  assert(not limited or #text <= 256, 'over max_size')\n"
    "  local out = assert(large:encode(v, style))\n"
    "  local again = large:decode(out)\n"
    "  assert(again ~= nil, 'the output is not JSON')\n"
    "  local depth = depth_of(v, again)\n"
    "  assert(not limited or depth <= 8, 'over max_depth')\n"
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
    if (!size) {
        return 0;
    }
    lua_pushvalue(L, 1);
    lua_pushinteger(L, data[0]);
    lua_pushlstring(L, (const char *)data + 1, size - 1);
    if (lua_pcall(L, 2, 0, 0)) {
        fprintf(stderr, "decode: %s\n", lua_tostring(L, -1));
        abort();
    }
    return 0;
}
