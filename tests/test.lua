-- SPDX-License-Identifier: MIT
-- Runs on LuaJIT and Lua 5.1 to 5.4. The module is on LUA_CPATH, see the Makefile.
local json = require("yyjson")
local null = json.null
local integers = math.type ~= nil
local rep = string.rep

local passed, failed = 0, 0

local function test(name, fn)
    local ok, err = pcall(fn)
    if ok then
        passed = passed + 1
    else
        failed = failed + 1
        print("not ok: " .. name .. ": " .. tostring(err))
    end
end

local function show(v)
    return type(v) == "string" and ("%q"):format(v:sub(1, 200)) or tostring(v)
end

local function eq(got, want)
    if got ~= want then
        error("got " .. show(got) .. ", want " .. show(want), 2)
    end
end

local function same(a, b)
    if type(a) ~= "table" or type(b) ~= "table" then
        return a == b
    end
    if json.is_array(a) ~= json.is_array(b) then
        return false
    end
    for k, v in pairs(a) do
        if not same(v, b[k]) then
            return false
        end
    end
    for k in pairs(b) do
        if a[k] == nil then
            return false
        end
    end
    return true
end

local function refused(message, ...)
    local value, err = ...
    eq(value, nil)
    if not tostring(err):find(message, 1, true) then
        error("got " .. show(err) .. ", want " .. show(message), 2)
    end
end

local function raises(message, fn, ...)
    local ok, err = pcall(fn, ...)
    eq(ok, false)
    if not tostring(err):find(message, 1, true) then
        error("got " .. show(err) .. ", want " .. show(message), 2)
    end
end

-- The programs that use the module already make these calls.
test("encode: scalars", function()
    eq(json.encode(true), "true")
    eq(json.encode(false), "false")
    eq(json.encode(42), "42")
    eq(json.encode(-7), "-7")
    eq(json.encode(3.14159), "3.14159")
    eq(json.encode(1e30), "1e30")
    eq(json.encode("hello"), '"hello"')
    eq(json.encode(null), "null")
end)

test("encode: containers", function()
    eq(json.encode({ key = "value" }), '{"key":"value"}')
    eq(json.encode({ outer = { inner = "data" } }), '{"outer":{"inner":"data"}}')
    eq(json.encode(json.array({ 1, "two", true, { nested = 42 } })), '[1,"two",true,{"nested":42}]')
    eq(json.encode({ {}, json.array({}), { json.new_array() } }), "[{},[],[[]]]")
end)

test("encode: a context gives the same as the module", function()
    local ctx = json.new()
    eq(ctx:encode({ a = json.array({ 1 }) }), '{"a":[1]}')
    eq(ctx:decode('{"a":1}').a, 1)
    eq(ctx:encode({ a = 1 }, json.WRITE_PRETTY), '{\n    "a": 1\n}')
    eq(ctx:decode("[1,/**/2]", json.READ_ALLOW_COMMENTS)[2], 2)
end)

test("encode: nil raises", function()
    raises("cannot encode nil", json.encode, nil)
    raises("cannot encode nil", json.encode)
    raises("cannot encode nil", function()
        return json.new():encode(nil)
    end)
end)

test("decode: scalars", function()
    eq(json.decode("null"), null)
    eq(json.decode("42"), 42)
    eq(json.decode("-42"), -42)
    eq(json.decode("true"), true)
    eq(json.decode("false"), false)
    eq(json.decode('"hello"'), "hello")
    eq(json.decode("1e30"), 1e30)
    eq(json.decode(" 1.5 "), 1.5)
end)

test("decode: containers", function()
    local v = json.decode('[1,"two",false,{"nested":{"a":[null,2]}},[[]],{}]')
    eq(#v, 6)
    eq(v[1], 1)
    eq(v[2], "two")
    eq(v[3], false)
    eq(v[4].nested.a[1], null)
    eq(v[4].nested.a[2], 2)
    eq(#v[5][1], 0)
    eq(next(v[6]), nil)
end)

test("decode: the last of two equal keys wins", function()
    eq(json.decode('{"a":1,"a":2}').a, 2)
end)

-- Null came from a global named after the module: nothing worked without it.
test("null needs no global variable", function()
    eq(rawget(_G, "yyjson"), nil)
    eq(json.decode('{"a":null}').a, null)
    eq(json.encode({ a = null }), '{"a":null}')
    rawset(_G, "yyjson", { null = 1 })
    local value, text = json.decode("[null]")[1], json.encode({ null })
    rawset(_G, "yyjson", nil)
    eq(value, null)
    eq(text, "[null]")
end)

test("null works in a coroutine and survives a cleared package.loaded", function()
    local text = coroutine.wrap(function()
        return json.encode(json.decode("[null]"))
    end)()
    eq(text, "[null]")
    package.loaded.yyjson = nil
    local again = require("yyjson")
    eq(rawequal(again.null, null), true)
    eq(again.encode(json.decode('[null,[],{"a":[]}]')), '[null,[],{"a":[]}]')
end)

test("null is not nil, false or a string", function()
    eq(null == nil, false)
    eq(type(null), "userdata")
    eq(null and true, true)
    eq(tostring(null), "null")
end)

-- Programs read a field of a value that may be null.
test("a field of null is nil", function()
    eq(null.name, nil)
    eq(json.decode('{"a":null}').a.b, nil)
    raises("", function()
        null.name = 1
    end)
end)

test("an empty array and an empty object stay apart", function()
    for _, text in ipairs({ "[]", "{}", "[[],{}]", '{"a":[]}', '{"a":{}}', "[{}]" }) do
        eq(json.encode(json.decode(text)), text)
    end
    eq(json.is_array(json.decode("[]")), true)
    eq(json.is_array(json.decode("{}")), false)
    eq(json.is_array({}), false)
    eq(json.is_array("[]"), false)
    eq(json.is_array(json.new_array(4)), true)
end)

test("a decoded array that is emptied or filled is still an array", function()
    local list = json.decode("[1]")
    list[1] = nil
    eq(json.encode(list), "[]")
    list[1], list[2] = "a", "b"
    eq(json.encode(list), '["a","b"]')
end)

test("array: marks and returns the table, refuses other values", function()
    local t = {}
    eq(json.array(t), t)
    eq(json.encode(t), "[]")
    refused("array expects a table", json.array(1))
    eq(#json.new_array(-5), 0)
    eq(#json.new_array(2 ^ 40), 0)
end)

test("a marked array writes its elements without the holes", function()
    eq(json.encode(json.array({ 1, 2, nil, 3 })), "[1,2,3]")
    eq(json.encode(json.array({ a = 1 })), "[]")
end)

test("an unmarked list is an array", function()
    eq(json.encode({ 1, 2, 3 }), "[1,2,3]")
    eq(json.encode({ a = { 1 } }), '{"a":[1]}')
    local shuffled = {}
    for i = 10, 1, -1 do
        shuffled[i] = i
    end
    eq(json.encode(shuffled), "[1,2,3,4,5,6,7,8,9,10]")
end)

test("a table that is not a list keeps every key", function()
    local v = json.decode(json.encode({ "one", name = "x" }))
    eq(v["1"], "one")
    eq(v.name, "x")
    eq(json.encode({ [5] = "a" }), '{"5":"a"}')
    eq(json.encode({ [-1] = "a" }), '{"-1":"a"}')
    eq(json.encode({ [2 ^ 40] = "a" }), '{"1099511627776":"a"}')
    v = json.decode(json.encode({ 1, 2, nil, 4 }))
    eq(v["4"] or v[4], 4)
    v = json.decode(json.encode({ 1, 2, [2.5] = 3 }) or "0")
    eq(v, 0)
end)

test("encode: values and keys JSON has no form for", function()
    refused("cannot encode a function", json.encode({ print }))
    refused("cannot encode a function", json.encode(print))
    refused("cannot encode a thread", json.encode({ a = coroutine.create(function() end) }))
    refused("cannot encode a userdata", json.encode({ io.stdout }))
    refused("cannot encode a boolean key", json.encode({ [true] = 1 }))
    refused("cannot encode a table key", json.encode({ [{}] = 1 }))
    refused("cannot encode a key that is a fraction", json.encode({ [1.5] = 1 }))
    refused("cannot encode a key that is a fraction", json.encode({ [1 / 0] = 1 }))
    refused("NaN or infinity", json.encode(0 / 0))
    refused("NaN or infinity", json.encode({ 1 / 0 }))
    refused("NaN or infinity", json.encode({ a = -1 / 0 }))
end)

test("strings: escapes, NUL and UTF-8 come back as they were", function()
    local all = {}
    for i = 0, 127 do
        all[#all + 1] = string.char(i)
    end
    local text = table.concat(all) .. "\195\184\226\130\172\240\159\152\128"
    eq(json.decode(json.encode(text)), text)
    eq(json.encode("a\0b"), '"a\\u0000b"')
    eq(json.encode({ ["a\0b"] = 1 }), '{"a\\u0000b":1}')
    eq(json.decode('{"a\\u0000b":1}')["a\0b"], 1)
    eq(json.decode('"\\ud83d\\ude00"'), "\240\159\152\128")
end)

test("strings: invalid UTF-8 is refused both ways", function()
    refused("invalid utf-8", json.encode("\255"))
    refused("invalid utf-8", json.encode({ ["\192\128"] = 1 }))
    refused("line 1, column 2", json.decode('"\255"'))
    refused("line 1", json.decode('"\\ud83d"'))
end)

-- A decoded number was cut to 32 bits, a time in milliseconds first of all.
test("integers over 32 bits", function()
    eq(json.decode("1700000000000"), 1700000000000)
    eq(json.decode("-1700000000000"), -1700000000000)
    eq(json.decode("2147483648"), 2147483648)
    eq(json.decode("4294967296"), 4294967296)
    eq(json.encode(1700000000000), "1700000000000")
    eq(json.encode(-2147483649), "-2147483649")
    eq(json.encode(json.decode("9007199254740991")), "9007199254740991")
end)

test("big integers: the nearest number, or a string on request", function()
    local flag = json.READ_BIG_NUMBERS_AS_STRINGS
    eq(json.decode("9007199254740992", flag), 9007199254740992)
    eq(json.decode("-9007199254740992", flag), -9007199254740992)
    if integers then
        eq(json.encode(json.decode("9223372036854775807")), "9223372036854775807")
        eq(json.encode(json.decode("-9223372036854775808")), "-9223372036854775808")
        eq(json.decode("9223372036854775807", flag), math.maxinteger)
    else
        eq(json.decode("9007199254740993", flag), "9007199254740993")
        eq(json.decode("-9007199254740993", flag), "-9007199254740993")
    end
    eq(json.decode("18446744073709551615"), 18446744073709551615.0)
    eq(json.decode("18446744073709551615", flag), "18446744073709551615")
    eq(json.decode("9223372036854775808", flag), "9223372036854775808")
    eq(json.decode("123456789012345678901234567890", flag), "123456789012345678901234567890")
    eq(json.decode("1e999", flag), "1e999")
    refused("line 1, column 1", json.decode("1e999"))
    eq(json.decode("1.5", flag), 1.5)
end)

test("numbers come back as they were", function()
    for _, n in ipairs({ 0, 1, -1, 0.1, 1 / 3, 5e-324, 1.7976931348623157e308, 2 ^ 53, 2 ^ 62, 2 ^ 63, -2 ^ 63, 2 ^ 64, 1e22 }) do
        eq(json.decode(json.encode(n)), n)
    end
    eq(1 / json.decode(json.encode(tonumber("-0.0"))), -1 / 0)
    if integers then
        eq(json.encode(1.0), "1.0")
        eq(math.type(json.decode("1")), "integer")
        eq(math.type(json.decode("1.0")), "float")
    end
end)

test("errors give line, column and byte", function()
    local value, err, at = json.decode('{"a": 1,\n "b": x}')
    eq(value, nil)
    eq(err, "line 2, column 7: unexpected character, expected a JSON value")
    eq(at, 16)
    value, err, at = json.decode("")
    eq(value, nil)
    eq(err, "line 1, column 1: input length is 0")
    eq(at, 1)
    value, err, at = json.decode("[1,2")
    eq(value, nil)
    eq(at, 5)
    eq(err:find("line 1, column 5: ", 1, true), 1)
    for _, bad in ipairs({ "nul", "[1,]", "{,}", "[1 2]", '{"a"}', "'a'", "01", "+1", "NaN", "[1]]", "\239\187\191[]", "/**/1", "\0", "[1]\0" }) do
        eq((json.decode(bad)), nil)
    end
end)

test("an error does not repeat the input", function()
    local _, err = json.decode('{"password":"hunter2" oops}')
    eq(err:find("hunter2", 1, true), nil)
    eq(err:find("password", 1, true), nil)
    _, err = json.encode({ secretkey = { hunter2 = print } })
    eq(err:find("hunter2", 1, true), nil)
end)

test("flags", function()
    eq(json.decode('{ /* c */ "x": 1 } // d', json.READ_ALLOW_COMMENTS).x, 1)
    eq(#json.decode("[1,2,]", json.READ_ALLOW_TRAILING_COMMAS), 2)
    eq(#json.decode("[1,/**/]", json.READ_ALLOW_COMMENTS + json.READ_ALLOW_TRAILING_COMMAS), 1)
    eq(json.encode(json.array({ 1, {} }), json.WRITE_PRETTY), "[\n    1,\n    {}\n]")
    eq(json.encode({ 1 }, json.WRITE_PRETTY_TWO_SPACES), "[\n  1\n]")
    eq(json.encode("</a>", json.WRITE_ESCAPE_SLASHES), '"<\\/a>"')
    eq(json.encode("\195\184", json.WRITE_ESCAPE_UNICODE), '"\\u00F8"')
    eq(json.encode(1, json.WRITE_NOFLAG), "1")
    eq(json.decode("1", json.READ_NOFLAG), 1)
end)

-- Bit 0 parses in place, inside a Lua string that others hold.
test("unknown flags raise", function()
    raises("unknown flag", json.decode, "[]", 1)
    raises("unknown flag", json.decode, "[]", 2)
    raises("unknown flag", json.decode, "[]", -1)
    raises("unknown flag", json.encode, 1, 2 ^ 20)
    raises("number expected", json.encode, 1, "x")
end)

test("wrong arguments raise", function()
    raises("string expected", json.decode)
    raises("string expected", json.decode, {})
    raises("table expected", json.new, 1)
    raises("unknown option 'max_dept'", json.new, { max_dept = 1 })
    raises("unknown option", json.new, { 1 })
    for _, bad in ipairs({ 0, -1, 1.5, 0 / 0, 1 / 0, 3001, "10", true }) do
        raises("max_depth must be a whole number from 1 to 3000", json.new, { max_depth = bad })
    end
    raises("max_size must be", json.new, { max_size = 2 ^ 31 })
    raises("yyjson.ctx", json.new().encode, io.stdout, 1)
    raises("yyjson.ctx", json.new().decode, {}, "1")
end)

local function nested(n)
    local t = {}
    for _ = 2, n do
        t = { t }
    end
    return t
end

test("max_depth", function()
    eq(type(json.decode(rep("[", 1000) .. rep("]", 1000))), "table")
    refused("nested deeper than 1000 levels", json.decode(rep("[", 1001) .. rep("]", 1001)))
    refused("nested deeper than 1000 levels", json.decode(rep('{"a":', 1001) .. "1" .. rep("}", 1001)))
    eq(json.encode(nested(1000)), rep("[", 999) .. "{}" .. rep("]", 999))
    refused("nested deeper than 1000 levels", json.encode(nested(1001)))

    local ctx = json.new({ max_depth = 2 })
    eq(ctx:encode(ctx:decode('[[1],{"a":2},[]]')), '[[1],{"a":2},[]]')
    refused("nested deeper than 2 levels", ctx:decode("[[[]]]"))
    refused("nested deeper than 2 levels", ctx:encode(nested(3)))

    ctx = json.new({ max_depth = 3000 })
    for _, open in ipairs({ "[", '{"a":' }) do
        local close = open == "[" and "]" or "}"
        local text = rep(open, 2999) .. "[]" .. rep(close, 2999)
        eq(ctx:encode(ctx:decode(text)), text)
        refused("nested deeper than 3000 levels", ctx:decode(rep(open, 3000) .. "[]" .. rep(close, 3000)))
    end
    refused("nested deeper than 3000 levels", ctx:decode(rep("[", 1000000)))
    refused("nested deeper than 3000 levels", ctx:encode(nested(3001)))
end)

test("a table that contains itself is refused", function()
    local t = {}
    t.t = t
    refused("contains itself", json.encode(t))
    t = json.array({})
    t[1] = t
    refused("contains itself", json.encode(t))
end)

test("max_size", function()
    local ctx = json.new({ max_size = 10 })
    eq(ctx:decode('"12345678"'), "12345678")
    refused("input is larger than max_size", ctx:decode('"123456789"'))
    eq(ctx:encode("12345678"), '"12345678"')
    refused("output is larger than max_size", ctx:encode("123456789"))
    refused("output is larger than max_size", ctx:encode("\1\1"))
    eq(ctx:encode({ 1, 2, 3, 4 }), "[1,2,3,4]")
    refused("output is larger than max_size", ctx:encode({ 1, 2, 3, 4, 5 }))
    eq(ctx:encode({ a = { {} } }), '{"a":[{}]}')
    refused("output is larger than max_size", ctx:encode({ abc = { {} } }))
    eq(ctx:encode({ {}, {}, {} }), "[{},{},{}]")
    ctx = json.new({ max_size = 9 })
    eq(ctx:encode({ 1 }, json.WRITE_PRETTY_TWO_SPACES), "[\n  1\n]")
    refused("output is larger than max_size", ctx:encode({ 11 }, json.WRITE_PRETTY))
end)

-- 2^40 paths through 40 tables: without the running count this never ends.
test("a small table with a huge text is refused early", function()
    local t = { 1 }
    for _ = 1, 40 do
        t = { t, t }
    end
    local start = os.clock()
    refused("output is larger than max_size", json.new({ max_size = 100000 }):encode(t))
    eq(os.clock() - start < 1, true)
end)

-- 100,000 numbers behind 900 levels of indent are 360 MB of spaces.
test("indent counts towards max_size before the text is written", function()
    local function peak()
        local file = io.open("/proc/self/status")
        local kb = file and tonumber(file:read("*a"):match("VmHWM:%s*(%d+)")) or 0
        if file then
            file:close()
        end
        return kb
    end
    local t = {}
    for i = 1, 100000 do
        t[i] = 1
    end
    for _ = 1, 900 do
        t = { t }
    end
    local before = peak()
    refused("output is larger than max_size", json.new({ max_size = 1000000 }):encode(t, json.WRITE_PRETTY))
    eq(peak() - before < 100000, true)
end)

test("large texts come back as they were", function()
    local list = json.new_array()
    for i = 1, 20000 do
        list[i] = { id = i, name = "name " .. i, list = json.array({ i, null }) }
    end
    local text = assert(json.encode(list))
    eq(#text > 700000, true)
    eq(same(json.decode(text), list), true)
    eq(#json.decode(json.encode(rep("x", 1000000))), 1000000)
end)

test("a call from a finalizer inside a call", function()
    local list = json.new_array()
    for i = 1, 3000 do
        list[i] = { a = json.array({ i, "text " .. i }) }
    end
    local text = json.encode(list)
    local ran = 0
    local function finalizer()
        ran = ran + 1
        assert(json.encode(json.decode('{"b":[1,2,{"c":null}]}')))
    end
    for _ = 1, 30 do
        for _ = 1, 50 do
            if newproxy then
                getmetatable(newproxy(true)).__gc = finalizer
            else
                setmetatable({}, { __gc = finalizer })
            end
        end
        eq(same(json.decode(text), list), true)
    end
    collectgarbage()
    eq(ran > 0, true)
end)

test("memory does not grow over failing and large calls", function()
    local file = io.open("/proc/self/statm")
    if not file then
        return
    end
    file:close()
    local function pages()
        local f = assert(io.open("/proc/self/statm"))
        local _, rss = f:read("*n", "*n")
        f:close()
        return rss
    end
    local text = '"' .. rep("x", 300000) .. '"'
    local function round()
        for _ = 1, 100 do
            json.encode(json.decode(text))
            json.decode("[" .. text)
            json.encode({ text, print })
        end
        collectgarbage()
        collectgarbage()
    end
    round()
    local before = pages()
    round()
    round()
    -- 200 leaked texts would be 60 MB.
    eq((pages() - before) * 4096 < 20000000, true)
end)

test("module table", function()
    eq(type(json._VERSION), "string")
    local f = assert(io.open("vendor/yyjson/yyjson.h"))
    eq(json._YYJSON_VERSION, f:read("*a"):match('YYJSON_VERSION_STRING "([^"]+)"'))
    f:close()
    eq(rawget(_G, "yyjson"), nil)
end)

print(("%d passed, %d failed (%s)"):format(passed, failed, jit and jit.version or _VERSION))
os.exit(failed == 0 and 0 or 1, true)
