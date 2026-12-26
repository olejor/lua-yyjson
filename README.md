# lua-yyjson

[![ci](https://github.com/olejor/lua-yyjson/actions/workflows/ci.yml/badge.svg)](https://github.com/olejor/lua-yyjson/actions/workflows/ci.yml)

JSON for LuaJIT and Lua 5.1 to 5.4, built on [yyjson](https://github.com/ibireme/yyjson) 0.13.0. It is one C module with
yyjson compiled in.

- An empty JSON list is still a list when you decode it and encode it again: `{"tags":[]}` doesn't become `{"tags":{}}`.
- Size and depth are limited, so text from strangers cannot use unlimited memory or overflow the stack.
- A parse error gives the line, the column and the byte.

This is a separate library from [mah0x211/lua-yyjson](https://github.com/mah0x211/lua-yyjson), `yyjson` on LuaRocks: both are
loaded as `yyjson`, so the two cannot be installed side by side.

```lua
local json = require("yyjson")

local v = json.decode('{"name":"Ada","tags":[],"age":null}')
print(v.name, v.age == json.null)   --> Ada  true

print(json.encode({ 1, 2, { a = true } }))   --> [1,2,{"a":true}]
print(json.encode(json.array({})))           --> []

local v, err, byte = json.decode('{"a": 1,\n "b": x}')
print(err, byte)   --> line 2, column 7: unexpected character, expected a JSON value   16
```

## Install

It needs Linux, a C compiler, GNU make and the Lua headers.

```sh
make LUA_PC=luajit            # the pkg-config name of your Lua: luajit, lua5.1, lua5.4 ...
sudo make LUA_PC=luajit install PREFIX=/usr/local
```

`install` writes `yyjson.so` to `PREFIX/lib/lua/5.1`, or the directory for your Lua version. `LUA_CMOD` sets the
directory directly. For OpenResty, which has its own LuaJIT:

```sh
R=/usr/local/openresty
make LUA=$R/luajit/bin/luajit LUA_CFLAGS=-I$R/luajit/include/luajit-2.1
sudo make LUA=$R/luajit/bin/luajit LUA_CFLAGS=-I$R/luajit/include/luajit-2.1 install LUA_CMOD=$R/lualib
```

## API

| Call | Result |
|---|---|
| `json.decode(text [, flags])` | the value; or `nil`, a message, and for a parse error the byte it was found at, counted from 1 |
| `json.encode(value [, flags])` | the text; or `nil` and a message |
| `json.new([options])` | a context with its own limits; `ctx:decode` and `ctx:encode` take the same arguments |
| `json.array(t)` | marks the table `t` as an array and returns it; this replaces its metatable |
| `json.new_array([n])` | a new empty array, with room for `n` elements |
| `json.is_array(v)` | whether `v` is a table marked as an array, as every decoded array is |
| `json.null` | JSON `null`; a field of it is `nil`, and `tostring` gives `null` |
| `json._VERSION`, `json._YYJSON_VERSION` | the version of this library, and of the yyjson inside it |

`false` and `null` are values too, so check for failure with `if v == nil`. A wrong argument, such as an unknown flag or
`encode(nil)`, raises an error.

### Flags

Add them together to use several: `json.READ_ALLOW_COMMENTS + json.READ_ALLOW_TRAILING_COMMAS`.

| Flag | |
|---|---|
| `READ_ALLOW_COMMENTS` | accepts `/* */` and `//` |
| `READ_ALLOW_TRAILING_COMMAS` | accepts `[1,2,]` |
| `READ_BIG_NUMBERS_AS_STRINGS` | gives a number that Lua cannot hold as a string of its digits |
| `WRITE_PRETTY` | one value a line, four spaces a level |
| `WRITE_PRETTY_TWO_SPACES` | the same with two spaces |
| `WRITE_ESCAPE_SLASHES` | writes `/` as `\/`, for JSON inside HTML |
| `WRITE_ESCAPE_UNICODE` | writes ASCII only |
| `READ_NOFLAG`, `WRITE_NOFLAG` | 0 |

### Limits

| Option of `json.new` | Default | Most | |
|---|---|---|---|
| `max_size` | 16 MiB | 1 GiB | bytes of text, read or written |
| `max_depth` | 1000 | 3000 | arrays and objects inside each other |

`json.encode` and `json.decode` use the defaults.

Nesting is limited both ways, and the outermost array or object counts as level 1. Anything deeper gives `nil` and
a message. A table that contains itself is stopped by the same limit. Use `json.new` for another limit, up to 3000:

```lua
local ctx = json.new({ max_depth = 2 })
print(ctx:decode("[[1]]"))      --> table
print(ctx:decode("[[[1]]]"))    --> nil  nested deeper than 2 levels
print(ctx:encode({ { {} } }))   --> nil  nested deeper than 2 levels, or a table that contains itself
```

Text made to use much memory, such as millions of empty arrays, took up to 33 times its size while it was decoded. For
text from strangers, set `max_size` to the largest you expect:

```lua
local ctx = json.new({ max_size = 64 * 1024, max_depth = 32 })
local v, err = ctx:decode(body)
```

### Tables

| Table | Written as |
|---|---|
| marked with `array` or `new_array`, or decoded from an array | an array of the elements that are not `nil` |
| the keys are exactly 1 to n | an array |
| empty | `{}` |
| anything else | an object; whole-number keys become strings |

`encode` also writes `ngx.null` and `cjson.null` as `null`. A table with both `t[1]` and `t["1"]` gives an object with the
key `"1"` twice. Metamethods are not called. Functions, threads, other userdata and LuaJIT `cdata` cannot be encoded.

### Numbers

| | LuaJIT, Lua 5.1 and 5.2 | Lua 5.3 and 5.4 |
|---|---|---|
| decoded integers are exact | up to 2^53 | from -2^63 to 2^63-1 |
| larger ones | the nearest number, or a string with `READ_BIG_NUMBERS_AS_STRINGS` | the same |
| `encode(1.0)` | `1` | `1.0` |

NaN and infinity cannot be encoded. Strings are UTF-8, and other bytes are refused both ways.

## Speed

Measured against the OpenResty fork of lua-cjson, release 2.1.0.14 built with `-O3`, on an Intel Core i9-9900K with gcc 13.
Times are microseconds a call, the best of 15 rounds in which the two took turns. The ratio is lua-cjson's time divided by
lua-yyjson's.

LuaJIT 2.1:

| Document | Bytes | encode, us | cjson, us | ratio | decode, us | cjson, us | ratio |
|---|---|---|---|---|---|---|---|
| 1 record | 197 | 0.92 | 1.59 | 1.7 | 0.90 | 1.75 | 1.9 |
| 100 records | 20603 | 108.28 | 228.88 | 2.1 | 93.81 | 175.66 | 1.9 |
| 10,000 records | 2153977 | 14554.00 | 23551.00 | 1.6 | 14311.00 | 24281.00 | 1.7 |
| 10,000 numbers | 126467 | 397.41 | 6208.00 | 15.6 | 278.44 | 1330.95 | 4.8 |
| 1,000 strings | 226573 | 104.95 | 396.41 | 3.8 | 149.96 | 475.43 | 3.2 |
| unmarked list of 10,000 | 48895 | 456.88 | 3441.91 | 7.5 | 180.72 | 325.34 | 1.8 |

Lua 5.4:

| Document | Bytes | encode, us | cjson, us | ratio | decode, us | cjson, us | ratio |
|---|---|---|---|---|---|---|---|
| 1 record | 197 | 1.41 | 1.55 | 1.1 | 1.68 | 2.83 | 1.7 |
| 100 records | 20605 | 84.23 | 152.65 | 1.8 | 112.80 | 304.20 | 2.7 |
| 10,000 records | 2154083 | 10228.50 | 16571.00 | 1.6 | 17805.00 | 28715.00 | 1.6 |
| 10,000 numbers | 127895 | 369.98 | 3753.31 | 10.1 | 283.80 | 1031.47 | 3.6 |
| 1,000 strings | 226573 | 149.92 | 360.98 | 2.4 | 158.36 | 493.63 | 3.1 |
| unmarked list of 10,000 | 48895 | 453.94 | 949.63 | 2.1 | 219.60 | 424.25 | 1.9 |

lua-cjson writes numbers with 14 digits by default and lua-yyjson writes as many as the number needs, so the two do not write the
same text for fractions. Measure on your own machine with lua-cjson on `LUA_CPATH`:

```sh
make LUA_PC=luajit bench
```

## Development

| Command | |
|---|---|
| `make check` | vendored sums, formatting, warnings as errors, versions |
| `make test` | the tests, a run that fails every allocation in turn, and the fuzz corpus |
| `make asan` | the tests under the address and undefined-behaviour sanitizers |
| `make fuzz` | libFuzzer on `decode` and `encode`, `FUZZ_SECONDS=60` each; needs clang |
| `make bench` | the tables above |

## Licence

MIT, see [LICENSE](LICENSE). yyjson is MIT too, see [vendor/yyjson/LICENSE](vendor/yyjson/LICENSE).
